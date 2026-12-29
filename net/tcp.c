#include "net.h"

#define NTCP          16
#define TCP_RX_SZ     8192
#define TCP_TX_SZ     1460
#define TCP_MSS       1460
#define TCP_ACCEPT_Q  8
#define TCP_INIT_RTO  20   /* 200ms at 10ms/tick */
#define TCP_MAX_RETRY 5

enum {
	TCPS_CLOSED      = 0,
	TCPS_LISTEN      = 1,
	TCPS_SYN_SENT    = 2,
	TCPS_SYN_RCVD    = 3,
	TCPS_ESTABLISHED = 4,
	TCPS_FIN_WAIT_1  = 5,
	TCPS_FIN_WAIT_2  = 6,
	TCPS_CLOSE_WAIT  = 7,
	TCPS_LAST_ACK    = 8,
	TCPS_TIME_WAIT   = 9,
};

struct TcpTcb {
	int used;
	int state;
	int user_closed;
	int peer_eof;
	int parent_idx; /* >= 0 if spawned by a LISTEN socket */
	int queued_for_accept;

	uint32_t local_ip;
	uint16_t local_port;
	uint32_t remote_ip;
	uint16_t remote_port;

	uint32_t snd_una;
	uint32_t snd_nxt;
	uint16_t snd_wnd;
	uint32_t rcv_nxt;

	/* Receive ring buffer */
	u_char rx_ring[TCP_RX_SZ];
	u_int  rx_head;
	u_int  rx_tail;
	u_int  rx_count;

	/* Single in-flight unacknowledged segment for clean stop-and-wait / RTO */
	u_char   tx_buf[TCP_TX_SZ];
	u_int    tx_len;
	uint8_t  tx_flags;
	uint32_t tx_seq;
	int      tx_inflight;
	uint32_t rto_ticks;
	uint32_t rto_deadline;
	int      retries;
	uint32_t tw_deadline;

	/* Listener accept queue (stores child TCB indices) */
	int accept_q[TCP_ACCEPT_Q];
	int accept_cnt;

	/* Deferred IPC waiter slots (-1 if none) */
	int connect_wait_slot;
	int accept_wait_slot;
	int recv_wait_slot;
	int send_wait_slot;
};

static struct TcpTcb tcbs[NTCP];
static uint16_t tcp_ephem_port = 50000;
static uint32_t tcp_iss_seed = 0x13572468U;

static void tcb_reset_slot(int i) {
	memset(&tcbs[i], 0, sizeof(struct TcpTcb));
	tcbs[i].parent_idx = -1;
	tcbs[i].connect_wait_slot = -1;
	tcbs[i].accept_wait_slot  = -1;
	tcbs[i].recv_wait_slot    = -1;
	tcbs[i].send_wait_slot    = -1;
}

void tcp_init(void) {
	for (int i = 0; i < NTCP; i++) {
		tcb_reset_slot(i);
	}
}

static uint32_t next_iss(void) {
	tcp_iss_seed += 64000U + net_cfg.ticks * 1024U;
	return tcp_iss_seed;
}

static int tcp_port_in_use(uint16_t port) {
	for (int i = 0; i < NTCP; i++) {
		if (tcbs[i].used && tcbs[i].local_port == port) {
			return 1;
		}
	}
	return 0;
}

static uint16_t tcp_alloc_port(void) {
	for (int tries = 0; tries < 15000; tries++) {
		uint16_t p = tcp_ephem_port++;
		if (tcp_ephem_port < 50000) {
			tcp_ephem_port = 50000;
		}
		if (!tcp_port_in_use(p)) {
			return p;
		}
	}
	return 0;
}

static void tcp_xmit_raw(uint32_t src_ip, uint32_t dst_ip,
			 uint16_t src_port, uint16_t dst_port,
			 uint32_t seq, uint32_t ack, uint8_t flags,
			 uint16_t wnd, const void *payload, u_int plen) {
	struct PktBuf *pkt = pkt_alloc();
	if (!pkt) {
		return;
	}
	u_int seg_len = sizeof(struct TcpHdr) + plen;
	u_char *seg = pkt_put(pkt, seg_len);
	struct TcpHdr *th = (struct TcpHdr *)seg;
	th->src_port = htons(src_port);
	th->dst_port = htons(dst_port);
	th->seq      = htonl(seq);
	th->ack      = htonl(ack);
	th->data_off = (uint8_t)((sizeof(struct TcpHdr) / 4U) << 4);
	th->flags    = flags;
	th->wnd      = htons(wnd);
	th->cksum    = 0;
	th->urg      = 0;
	if (plen > 0 && payload != NULL) {
		memcpy(seg + sizeof(struct TcpHdr), payload, plen);
	}

	uint32_t eff_src = ((dst_ip >> 24) == 127) ? INADDR_LOOPBACK
			 : (src_ip != 0 ? src_ip : net_cfg.ip);
	th->cksum = inet_pseudo_cksum(eff_src, dst_ip, IPPROTO_TCP, seg, seg_len);
	ip_output(pkt, dst_ip, IPPROTO_TCP);
}

static void tcp_send_tcb_seg(struct TcpTcb *t, uint32_t seq, uint8_t flags,
			     const void *data, u_int len) {
	uint16_t wnd = (uint16_t)(TCP_RX_SZ - t->rx_count);
	tcp_xmit_raw(t->local_ip, t->remote_ip, t->local_port, t->remote_port,
		     seq, t->rcv_nxt, flags, wnd, data, len);
}

static void tcp_arm_inflight(struct TcpTcb *t, uint32_t seq, uint8_t flags,
			     const void *data, u_int len) {
	t->tx_seq = seq;
	t->tx_flags = flags;
	t->tx_len = len;
	if (len > 0 && data != NULL) {
		memcpy(t->tx_buf, data, len);
	}
	t->tx_inflight = 1;
	t->retries = 0;
	t->rto_ticks = TCP_INIT_RTO;
	t->rto_deadline = net_cfg.ticks + t->rto_ticks;
	tcp_send_tcb_seg(t, seq, flags, (len > 0) ? t->tx_buf : NULL, len);
}

static void tcb_wake_all_err(struct TcpTcb *t, int err) {
	if (t->connect_wait_slot >= 0) {
		int ws = t->connect_wait_slot;
		t->connect_wait_slot = -1;
		net_wake_waiter(ws, err);
	}
	if (t->accept_wait_slot >= 0) {
		int ws = t->accept_wait_slot;
		t->accept_wait_slot = -1;
		net_wake_waiter(ws, err);
	}
	if (t->recv_wait_slot >= 0) {
		int ws = t->recv_wait_slot;
		t->recv_wait_slot = -1;
		net_wake_waiter(ws, (err == 0) ? 0 : err);
	}
	if (t->send_wait_slot >= 0) {
		int ws = t->send_wait_slot;
		t->send_wait_slot = -1;
		net_wake_waiter(ws, err);
	}
}

static void tcb_free_if_orphan(int idx) {
	struct TcpTcb *t = &tcbs[idx];
	if (t->user_closed &&
	    (t->state == TCPS_CLOSED || t->state == TCPS_TIME_WAIT)) {
		tcb_wake_all_err(t, 0);
		tcb_reset_slot(idx);
	}
}

static u_int tcb_rx_pop(struct TcpTcb *t, void *dst, u_int maxlen) {
	u_int n = (t->rx_count < maxlen) ? t->rx_count : maxlen;
	u_char *out = (u_char *)dst;
	for (u_int i = 0; i < n; i++) {
		out[i] = t->rx_ring[t->rx_head];
		t->rx_head = (t->rx_head + 1) % TCP_RX_SZ;
	}
	t->rx_count -= n;
	return n;
}

static void tcb_try_flush_recv_waiter(struct TcpTcb *t) {
	if (t->recv_wait_slot < 0) {
		return;
	}
	if (t->rx_count == 0 && !t->peer_eof && t->state != TCPS_CLOSED) {
		return;
	}
	int ws = t->recv_wait_slot;
	t->recv_wait_slot = -1;
	struct Netreq_io *rq = (struct Netreq_io *)net_waiter_page(ws);
	u_int got = 0;
	if (rq && t->rx_count > 0) {
		u_int ask = (rq->len < NET_MAX_PAYLOAD) ? rq->len : NET_MAX_PAYLOAD;
		got = tcb_rx_pop(t, rq->buf, ask);
	}
	net_wake_waiter(ws, (int)got);
}

static void tcb_deliver_to_listener(int child_idx) {
	struct TcpTcb *child = &tcbs[child_idx];
	int pidx = child->parent_idx;
	if (pidx < 0 || pidx >= NTCP || !tcbs[pidx].used ||
	    tcbs[pidx].state != TCPS_LISTEN) {
		return;
	}
	struct TcpTcb *listener = &tcbs[pidx];
	if (listener->accept_wait_slot >= 0) {
		int ws = listener->accept_wait_slot;
		listener->accept_wait_slot = -1;
		struct Netreq_addr *rq = (struct Netreq_addr *)net_waiter_page(ws);
		if (rq) {
			rq->ip = child->remote_ip;
			rq->port = child->remote_port;
		}
		child->parent_idx = -1;
		child->queued_for_accept = 0;
		net_wake_waiter(ws, MAKE_TCP_ID(child_idx));
		return;
	}

	if (listener->accept_cnt < TCP_ACCEPT_Q && !child->queued_for_accept) {
		listener->accept_q[listener->accept_cnt++] = child_idx;
		child->queued_for_accept = 1;
	}
}

static void tcb_try_pump_send_waiter(struct TcpTcb *t) {
	if (t->send_wait_slot < 0 || t->tx_inflight) {
		return;
	}
	if (t->state != TCPS_ESTABLISHED && t->state != TCPS_CLOSE_WAIT) {
		int ws = t->send_wait_slot;
		t->send_wait_slot = -1;
		net_wake_waiter(ws, -E_INVAL);
		return;
	}
	int ws = t->send_wait_slot;
	t->send_wait_slot = -1;
	struct Netreq_io *rq = (struct Netreq_io *)net_waiter_page(ws);
	if (!rq || rq->len == 0) {
		net_wake_waiter(ws, 0);
		return;
	}
	u_int chunk = (rq->len < TCP_MSS) ? rq->len : TCP_MSS;
	uint32_t seq = t->snd_nxt;
	t->snd_nxt += chunk;
	tcp_arm_inflight(t, seq, TCP_PSH | TCP_ACK, rq->buf, chunk);
	net_wake_waiter(ws, (int)chunk);
}

void tcp_input(struct PktBuf *pkt, uint32_t src_ip) {
	if (pkt->len < sizeof(struct TcpHdr)) {
		pkt_free(pkt);
		return;
	}
	struct TcpHdr *th = (struct TcpHdr *)pkt->data;
	u_int hdr_len = (u_int)(th->data_off >> 4) * 4U;
	if (hdr_len < sizeof(struct TcpHdr) || pkt->len < hdr_len) {
		pkt_free(pkt);
		return;
	}

	uint32_t local_chk_ip = ((src_ip >> 24) == 127) ? INADDR_LOOPBACK : net_cfg.ip;
	if (inet_pseudo_cksum(src_ip, local_chk_ip, IPPROTO_TCP, pkt->data, pkt->len) != 0) {
		pkt_free(pkt);
		return;
	}

	uint16_t src_port = ntohs(th->src_port);
	uint16_t dst_port = ntohs(th->dst_port);
	uint32_t seq      = ntohl(th->seq);
	uint32_t ack      = ntohl(th->ack);
	uint8_t  flags    = th->flags;
	uint16_t wnd      = ntohs(th->wnd);

	u_char *payload = pkt->data + hdr_len;
	u_int plen = pkt->len - hdr_len;

	/* 1. Exact 4-tuple match first */
	int match = -1;
	for (int i = 0; i < NTCP; i++) {
		struct TcpTcb *t = &tcbs[i];
		if (t->used && t->state != TCPS_LISTEN && t->state != TCPS_CLOSED &&
		    t->local_port == dst_port && t->remote_ip == src_ip &&
		    t->remote_port == src_port) {
			match = i;
			break;
		}
	}

	/* 2. Fallback to LISTEN socket on dst_port */
	if (match < 0) {
		for (int i = 0; i < NTCP; i++) {
			struct TcpTcb *t = &tcbs[i];
			if (t->used && t->state == TCPS_LISTEN && t->local_port == dst_port) {
				match = i;
				break;
			}
		}
	}

	if (match < 0) {
		if (!(flags & TCP_RST)) {
			if (flags & TCP_ACK) {
				tcp_xmit_raw(0, src_ip, dst_port, src_port, ack, 0, TCP_RST, 0, NULL, 0);
			} else {
				uint32_t rlen = plen + ((flags & TCP_SYN) ? 1U : 0U) + ((flags & TCP_FIN) ? 1U : 0U);
				tcp_xmit_raw(0, src_ip, dst_port, src_port, 0, seq + rlen,
					     TCP_RST | TCP_ACK, 0, NULL, 0);
			}
		}
		pkt_free(pkt);
		return;
	}

	struct TcpTcb *t = &tcbs[match];

	/* LISTEN state: allocate child TCB on SYN */
	if (t->state == TCPS_LISTEN) {
		if ((flags & TCP_RST) || (flags & TCP_ACK) || !(flags & TCP_SYN)) {
			pkt_free(pkt);
			return;
		}
		int cidx = -1;
		for (int i = 0; i < NTCP; i++) {
			if (!tcbs[i].used) {
				cidx = i;
				break;
			}
		}
		if (cidx < 0) {
			pkt_free(pkt);
			return;
		}
		tcb_reset_slot(cidx);
		struct TcpTcb *c = &tcbs[cidx];
		c->used        = 1;
		c->state       = TCPS_SYN_RCVD;
		c->parent_idx  = match;
		c->local_ip    = ((src_ip >> 24) == 127) ? INADDR_LOOPBACK : net_cfg.ip;
		c->local_port  = dst_port;
		c->remote_ip   = src_ip;
		c->remote_port = src_port;
		c->rcv_nxt     = seq + 1;
		c->snd_una     = next_iss();
		c->snd_nxt     = c->snd_una + 1;
		c->snd_wnd     = wnd;

		tcp_arm_inflight(c, c->snd_una, TCP_SYN | TCP_ACK, NULL, 0);
		pkt_free(pkt);
		return;
	}

	/* Handle RST */
	if (flags & TCP_RST) {
		t->state = TCPS_CLOSED;
		t->tx_inflight = 0;
		t->peer_eof = 1;
		tcb_wake_all_err(t, -E_INVAL);
		tcb_free_if_orphan(match);
		pkt_free(pkt);
		return;
	}

	/* SYN_SENT state: expecting SYN|ACK */
	if (t->state == TCPS_SYN_SENT) {
		if ((flags & TCP_SYN) && (flags & TCP_ACK) && ack == t->snd_nxt) {
			t->snd_una     = ack;
			t->rcv_nxt     = seq + 1;
			t->snd_wnd     = wnd;
			t->tx_inflight = 0;
			t->state       = TCPS_ESTABLISHED;
			tcp_send_tcb_seg(t, t->snd_nxt, TCP_ACK, NULL, 0);
			if (t->connect_wait_slot >= 0) {
				int ws = t->connect_wait_slot;
				t->connect_wait_slot = -1;
				net_wake_waiter(ws, 0);
			}
		}
		pkt_free(pkt);
		return;
	}

	/* Process ACK progression */
	if (flags & TCP_ACK) {
		t->snd_wnd = wnd;
		if ((int32_t)(ack - t->snd_una) > 0 && (int32_t)(ack - t->snd_nxt) <= 0) {
			t->snd_una = ack;
			if (t->snd_una == t->snd_nxt) {
				t->tx_inflight = 0;
			}
		}

		if (t->state == TCPS_SYN_RCVD && t->snd_una == t->snd_nxt) {
			t->state = TCPS_ESTABLISHED;
			tcb_deliver_to_listener(match);
		} else if (t->state == TCPS_FIN_WAIT_1 && t->snd_una == t->snd_nxt) {
			t->state = TCPS_FIN_WAIT_2;
		} else if (t->state == TCPS_LAST_ACK && t->snd_una == t->snd_nxt) {
			t->state = TCPS_CLOSED;
			tcb_free_if_orphan(match);
			pkt_free(pkt);
			return;
		}

		/* If user already called close() while data was in flight, send deferred FIN now */
		if (t->user_closed && !t->tx_inflight) {
			if (t->state == TCPS_ESTABLISHED) {
				uint32_t fseq = t->snd_nxt++;
				t->state = TCPS_FIN_WAIT_1;
				tcp_arm_inflight(t, fseq, TCP_FIN | TCP_ACK, NULL, 0);
			} else if (t->state == TCPS_CLOSE_WAIT) {
				uint32_t fseq = t->snd_nxt++;
				t->state = TCPS_LAST_ACK;
				tcp_arm_inflight(t, fseq, TCP_FIN | TCP_ACK, NULL, 0);
			}
		} else {
			tcb_try_pump_send_waiter(t);
		}
	}

	/* Process incoming payload in-order */
	int need_ack = 0;
	if (plen > 0 && (t->state == TCPS_ESTABLISHED ||
			 t->state == TCPS_FIN_WAIT_1 ||
			 t->state == TCPS_FIN_WAIT_2)) {
		if (seq == t->rcv_nxt) {
			u_int space = TCP_RX_SZ - t->rx_count;
			u_int take = (plen < space) ? plen : space;
			for (u_int i = 0; i < take; i++) {
				t->rx_ring[t->rx_tail] = payload[i];
				t->rx_tail = (t->rx_tail + 1) % TCP_RX_SZ;
			}
			t->rx_count += take;
			t->rcv_nxt += take;
			need_ack = 1;
			tcb_try_flush_recv_waiter(t);
		} else {
			/* Out-of-order or duplicate segment: re-ACK expected rcv_nxt */
			need_ack = 1;
		}
	}

	/* Process incoming FIN */
	if ((flags & TCP_FIN) && seq + plen == t->rcv_nxt) {
		t->rcv_nxt += 1;
		t->peer_eof = 1;
		need_ack = 1;

		if (t->state == TCPS_ESTABLISHED) {
			t->state = TCPS_CLOSE_WAIT;
		} else if (t->state == TCPS_FIN_WAIT_1) {
			if (t->snd_una == t->snd_nxt) {
				t->state = TCPS_TIME_WAIT;
				t->tw_deadline = net_cfg.ticks + 50;
			} else {
				t->state = TCPS_LAST_ACK;
			}
		} else if (t->state == TCPS_FIN_WAIT_2) {
			t->state = TCPS_TIME_WAIT;
			t->tw_deadline = net_cfg.ticks + 50;
		}
		tcb_try_flush_recv_waiter(t);
	}

	if (need_ack) {
		tcp_send_tcb_seg(t, t->snd_nxt, TCP_ACK, NULL, 0);
	}

	tcb_free_if_orphan(match);
	pkt_free(pkt);
}

void tcp_tick(void) {
	for (int i = 0; i < NTCP; i++) {
		struct TcpTcb *t = &tcbs[i];
		if (!t->used) {
			continue;
		}
		if (t->state == TCPS_TIME_WAIT &&
		    (int32_t)(net_cfg.ticks - t->tw_deadline) >= 0) {
			t->state = TCPS_CLOSED;
			tcb_free_if_orphan(i);
			continue;
		}
		if (t->tx_inflight && (int32_t)(net_cfg.ticks - t->rto_deadline) >= 0) {
			if (t->retries >= TCP_MAX_RETRY) {
				tcp_send_tcb_seg(t, t->snd_nxt, TCP_RST, NULL, 0);
				t->tx_inflight = 0;
				t->state = TCPS_CLOSED;
				tcb_wake_all_err(t, -E_TIMEOUT);
				tcb_free_if_orphan(i);
			} else {
				t->retries++;
				t->rto_ticks *= 2;
				t->rto_deadline = net_cfg.ticks + t->rto_ticks;
				tcp_send_tcb_seg(t, t->tx_seq, t->tx_flags,
						 (t->tx_len > 0) ? t->tx_buf : NULL, t->tx_len);
			}
		}
	}
}

/* ---------------- Socket Operations for net_serv ---------------- */

int tcp_sock_open(void) {
	for (int i = 0; i < NTCP; i++) {
		if (!tcbs[i].used) {
			tcb_reset_slot(i);
			tcbs[i].used = 1;
			tcbs[i].state = TCPS_CLOSED;
			return MAKE_TCP_ID(i);
		}
	}
	return -E_MAX_OPEN;
}

int tcp_sock_bind(int idx, uint32_t ip, uint16_t port) {
	if (idx < 0 || idx >= NTCP || !tcbs[idx].used || tcbs[idx].state != TCPS_CLOSED) {
		return -E_INVAL;
	}
	if (port == 0) {
		port = tcp_alloc_port();
		if (port == 0) {
			return -E_NO_MEM;
		}
	} else {
		for (int i = 0; i < NTCP; i++) {
			if (i != idx && tcbs[i].used && tcbs[i].state == TCPS_LISTEN &&
			    tcbs[i].local_port == port) {
				return -E_INVAL;
			}
		}
	}
	tcbs[idx].local_ip = ip;
	tcbs[idx].local_port = port;
	return 0;
}

int tcp_sock_listen(int idx, uint16_t backlog) {
	(void)backlog;
	if (idx < 0 || idx >= NTCP || !tcbs[idx].used || tcbs[idx].state != TCPS_CLOSED) {
		return -E_INVAL;
	}
	if (tcbs[idx].local_port == 0) {
		tcbs[idx].local_port = tcp_alloc_port();
	}
	tcbs[idx].state = TCPS_LISTEN;
	tcbs[idx].accept_cnt = 0;
	return 0;
}

void tcp_sock_accept(int idx, u_int caller_envid, struct Netreq_addr *rq) {
	if (idx < 0 || idx >= NTCP || !tcbs[idx].used || tcbs[idx].state != TCPS_LISTEN) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	struct TcpTcb *t = &tcbs[idx];
	if (t->accept_cnt > 0) {
		int cidx = t->accept_q[0];
		for (int i = 0; i < t->accept_cnt - 1; i++) {
			t->accept_q[i] = t->accept_q[i + 1];
		}
		t->accept_cnt--;
		struct TcpTcb *c = &tcbs[cidx];
		c->parent_idx = -1;
		c->queued_for_accept = 0;
		rq->ip = c->remote_ip;
		rq->port = c->remote_port;
		ipc_send(caller_envid, (u_int)MAKE_TCP_ID(cidx), 0, 0);
		return;
	}

	if (t->accept_wait_slot >= 0) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	void *page = NULL;
	int ws = net_stash_waiter(caller_envid, &page);
	if (ws < 0) {
		ipc_send(caller_envid, (u_int)ws, 0, 0);
		return;
	}
	t->accept_wait_slot = ws;
}

void tcp_sock_connect(int idx, u_int caller_envid, uint32_t dst_ip, uint16_t dst_port) {
	if (idx < 0 || idx >= NTCP || !tcbs[idx].used || tcbs[idx].state != TCPS_CLOSED ||
	    dst_ip == 0 || dst_port == 0) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	struct TcpTcb *t = &tcbs[idx];
	if (t->local_port == 0) {
		t->local_port = tcp_alloc_port();
	}
	t->local_ip    = ((dst_ip >> 24) == 127) ? INADDR_LOOPBACK : net_cfg.ip;
	t->remote_ip   = dst_ip;
	t->remote_port = dst_port;
	t->snd_una     = next_iss();
	t->snd_nxt     = t->snd_una + 1;
	t->rcv_nxt     = 0;
	t->state       = TCPS_SYN_SENT;

	void *page = NULL;
	int ws = net_stash_waiter(caller_envid, &page);
	if (ws < 0) {
		t->state = TCPS_CLOSED;
		ipc_send(caller_envid, (u_int)ws, 0, 0);
		return;
	}
	t->connect_wait_slot = ws;
	tcp_arm_inflight(t, t->snd_una, TCP_SYN, NULL, 0);
}

void tcp_sock_send(int idx, u_int caller_envid, struct Netreq_io *rq) {
	if (idx < 0 || idx >= NTCP || !tcbs[idx].used) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	struct TcpTcb *t = &tcbs[idx];
	if (t->state != TCPS_ESTABLISHED && t->state != TCPS_CLOSE_WAIT) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	if (rq->len == 0) {
		ipc_send(caller_envid, 0, 0, 0);
		return;
	}

	if (!t->tx_inflight) {
		u_int chunk = (rq->len < TCP_MSS) ? rq->len : TCP_MSS;
		uint32_t seq = t->snd_nxt;
		t->snd_nxt += chunk;
		tcp_arm_inflight(t, seq, TCP_PSH | TCP_ACK, rq->buf, chunk);
		ipc_send(caller_envid, chunk, 0, 0);
		return;
	}

	/* Previous segment still awaiting ACK -> defer reply until ACK arrives */
	if (t->send_wait_slot >= 0) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	void *page = NULL;
	int ws = net_stash_waiter(caller_envid, &page);
	if (ws < 0) {
		ipc_send(caller_envid, (u_int)ws, 0, 0);
		return;
	}
	t->send_wait_slot = ws;
}

void tcp_sock_recv(int idx, u_int caller_envid, struct Netreq_io *rq) {
	if (idx < 0 || idx >= NTCP || !tcbs[idx].used) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	struct TcpTcb *t = &tcbs[idx];
	if (t->rx_count > 0) {
		u_int ask = (rq->len < NET_MAX_PAYLOAD) ? rq->len : NET_MAX_PAYLOAD;
		u_int got = tcb_rx_pop(t, rq->buf, ask);
		ipc_send(caller_envid, got, 0, 0);
		return;
	}
	if (t->peer_eof || t->state == TCPS_CLOSED || t->state == TCPS_CLOSE_WAIT) {
		ipc_send(caller_envid, 0, 0, 0);
		return;
	}

	if (t->recv_wait_slot >= 0) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	void *page = NULL;
	int ws = net_stash_waiter(caller_envid, &page);
	if (ws < 0) {
		ipc_send(caller_envid, (u_int)ws, 0, 0);
		return;
	}
	t->recv_wait_slot = ws;
}

int tcp_sock_close(int idx) {
	if (idx < 0 || idx >= NTCP || !tcbs[idx].used) {
		return -E_INVAL;
	}
	struct TcpTcb *t = &tcbs[idx];
	t->user_closed = 1;

	if (t->state == TCPS_CLOSED || t->state == TCPS_LISTEN || t->state == TCPS_SYN_SENT) {
		/* Also close any unaccepted child connections if listener closes */
		if (t->state == TCPS_LISTEN) {
			for (int i = 0; i < t->accept_cnt; i++) {
				int cidx = t->accept_q[i];
				if (tcbs[cidx].used) {
					tcb_reset_slot(cidx);
				}
			}
		}
		tcb_wake_all_err(t, 0);
		tcb_reset_slot(idx);
		return 0;
	}

	if (!t->tx_inflight) {
		if (t->state == TCPS_ESTABLISHED || t->state == TCPS_SYN_RCVD) {
			uint32_t fseq = t->snd_nxt++;
			t->state = TCPS_FIN_WAIT_1;
			tcp_arm_inflight(t, fseq, TCP_FIN | TCP_ACK, NULL, 0);
		} else if (t->state == TCPS_CLOSE_WAIT) {
			uint32_t fseq = t->snd_nxt++;
			t->state = TCPS_LAST_ACK;
			tcp_arm_inflight(t, fseq, TCP_FIN | TCP_ACK, NULL, 0);
		}
	}
	tcb_free_if_orphan(idx);
	return 0;
}
