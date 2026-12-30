#include "net.h"

#define NUDP        16
#define UDP_RX_MAX  16

struct UdpRxMeta {
	uint32_t src_ip;
	uint16_t src_port;
};

struct UdpPcb {
	int used;
	uint32_t local_ip;
	uint16_t local_port;
	uint32_t remote_ip;
	uint16_t remote_port;

	struct PktBuf *rx_head;
	struct PktBuf *rx_tail;
	int rx_count;

	int recv_wait_slot; /* >= 0 when a client is blocked in recvfrom/read */
};

static struct UdpPcb udps[NUDP];
static uint16_t udp_ephem_port = 49152;

void udp_init(void) {
	for (int i = 0; i < NUDP; i++) {
		memset(&udps[i], 0, sizeof(struct UdpPcb));
		udps[i].recv_wait_slot = -1;
	}
}

static int udp_port_in_use(uint16_t port) {
	for (int i = 0; i < NUDP; i++) {
		if (udps[i].used && udps[i].local_port == port) {
			return 1;
		}
	}
	return 0;
}

static uint16_t udp_alloc_port(void) {
	for (int tries = 0; tries < 16384; tries++) {
		uint16_t p = udp_ephem_port++;
		if (udp_ephem_port < 49152) {
			udp_ephem_port = 49152;
		}
		if (!udp_port_in_use(p)) {
			return p;
		}
	}
	return 0;
}

int udp_sock_open(void) {
	for (int i = 0; i < NUDP; i++) {
		if (!udps[i].used) {
			memset(&udps[i], 0, sizeof(struct UdpPcb));
			udps[i].used = 1;
			udps[i].recv_wait_slot = -1;
			return MAKE_UDP_ID(i);
		}
	}
	return -E_MAX_OPEN;
}

int udp_sock_bind(int idx, uint32_t ip, uint16_t port) {
	if (idx < 0 || idx >= NUDP || !udps[idx].used) {
		return -E_INVAL;
	}
	if (port == 0) {
		port = udp_alloc_port();
		if (port == 0) {
			return -E_NO_MEM;
		}
	} else {
		for (int i = 0; i < NUDP; i++) {
			if (i != idx && udps[i].used && udps[i].local_port == port) {
				return -E_INVAL;
			}
		}
	}
	udps[idx].local_ip = ip;
	udps[idx].local_port = port;
	return 0;
}

int udp_sock_connect(int idx, uint32_t dst_ip, uint16_t dst_port) {
	if (idx < 0 || idx >= NUDP || !udps[idx].used) {
		return -E_INVAL;
	}
	if (udps[idx].local_port == 0) {
		udps[idx].local_port = udp_alloc_port();
	}
	udps[idx].remote_ip = dst_ip;
	udps[idx].remote_port = dst_port;
	return 0;
}

int udp_sock_send(int idx, const void *data, u_int len, uint32_t dst_ip, uint16_t dst_port) {
	if (idx < 0 || idx >= NUDP || !udps[idx].used) {
		return -E_INVAL;
	}
	struct UdpPcb *u = &udps[idx];
	if (dst_ip == 0) {
		dst_ip = u->remote_ip;
	}
	if (dst_port == 0) {
		dst_port = u->remote_port;
	}
	if (dst_ip == 0 || dst_port == 0) {
		return -E_INVAL;
	}
	if (u->local_port == 0) {
		u->local_port = udp_alloc_port();
	}
	if (len > 1472) {
		len = 1472;
	}

	struct PktBuf *pkt = pkt_alloc();
	if (!pkt) {
		return -E_NO_MEM;
	}

	u_int udp_len = sizeof(struct UdpHdr) + len;
	u_char *seg = pkt_put(pkt, udp_len);
	struct UdpHdr *uh = (struct UdpHdr *)seg;
	uh->src_port = htons(u->local_port);
	uh->dst_port = htons(dst_port);
	uh->len      = htons((uint16_t)udp_len);
	uh->cksum    = 0;
	if (len > 0) {
		memcpy(seg + sizeof(struct UdpHdr), data, len);
	}

	uint32_t src_ip = ((dst_ip >> 24) == 127) ? INADDR_LOOPBACK : net_cfg.ip;
	uint16_t ck = inet_pseudo_cksum(src_ip, dst_ip, IPPROTO_UDP, seg, udp_len);
	uh->cksum = (ck == 0) ? 0xFFFFU : ck;

	int r = ip_output(pkt, dst_ip, IPPROTO_UDP);
	return (r < 0) ? r : (int)len;
}

void udp_input(struct PktBuf *pkt, uint32_t src_ip) {
	if (pkt->len < sizeof(struct UdpHdr)) {
		pkt_free(pkt);
		return;
	}
	struct UdpHdr *uh = (struct UdpHdr *)pkt->data;
	u_int udp_len = ntohs(uh->len);
	if (udp_len < sizeof(struct UdpHdr) || udp_len > pkt->len) {
		pkt_free(pkt);
		return;
	}
	pkt->len = udp_len;

	uint16_t src_port = ntohs(uh->src_port);
	uint16_t dst_port = ntohs(uh->dst_port);
	pkt_pull(pkt, sizeof(struct UdpHdr));

	/* Find matching UDP PCB */
	struct UdpPcb *target = NULL;
	for (int i = 0; i < NUDP; i++) {
		if (udps[i].used && udps[i].local_port == dst_port) {
			target = &udps[i];
			break;
		}
	}
	if (!target) {
		pkt_free(pkt);
		return;
	}

	/* If a client is currently waiting in recvfrom(), deliver directly! */
	if (target->recv_wait_slot >= 0) {
		int ws = target->recv_wait_slot;
		target->recv_wait_slot = -1;
		struct Netreq_io *rq = (struct Netreq_io *)net_waiter_page(ws);
		int copy_len = 0;
		if (rq) {
			copy_len = (pkt->len < rq->len) ? (int)pkt->len : (int)rq->len;
			if (copy_len > NET_MAX_PAYLOAD) {
				copy_len = NET_MAX_PAYLOAD;
			}
			if (copy_len > 0) {
				memcpy(rq->buf, pkt->data, (size_t)copy_len);
			}
			rq->peer_ip = src_ip;
			rq->peer_port = src_port;
		}
		pkt_free(pkt);
		net_wake_waiter(ws, copy_len);
		return;
	}

	/* Otherwise queue in PCB rx_queue (store peer address in headroom!) */
	if (target->rx_count >= UDP_RX_MAX) {
		pkt_free(pkt);
		return;
	}
	struct UdpRxMeta *meta = (struct UdpRxMeta *)pkt_push(pkt, sizeof(struct UdpRxMeta));
	meta->src_ip = src_ip;
	meta->src_port = src_port;
	pkt->next = NULL;
	if (target->rx_tail) {
		target->rx_tail->next = pkt;
		target->rx_tail = pkt;
	} else {
		target->rx_head = target->rx_tail = pkt;
	}
	target->rx_count++;
}

void udp_sock_recv(int idx, u_int caller_envid, struct Netreq_io *rq) {
	if (idx < 0 || idx >= NUDP || !udps[idx].used) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	struct UdpPcb *u = &udps[idx];
	if (u->rx_head != NULL) {
		struct PktBuf *pkt = u->rx_head;
		u->rx_head = pkt->next;
		if (!u->rx_head) {
			u->rx_tail = NULL;
		}
		u->rx_count--;

		struct UdpRxMeta *meta = (struct UdpRxMeta *)pkt_pull(pkt, sizeof(struct UdpRxMeta));
		rq->peer_ip = meta->src_ip;
		rq->peer_port = meta->src_port;

		u_int copy_len = (pkt->len < rq->len) ? pkt->len : rq->len;
		if (copy_len > NET_MAX_PAYLOAD) {
			copy_len = NET_MAX_PAYLOAD;
		}
		if (copy_len > 0) {
			memcpy(rq->buf, pkt->data, copy_len);
		}
		pkt_free(pkt);
		ipc_send(caller_envid, copy_len, 0, 0);
		return;
	}

	/* Queue empty -> defer IPC reply until packet arrives */
	if (u->recv_wait_slot >= 0) {
		ipc_send(caller_envid, (u_int)(-E_INVAL), 0, 0);
		return;
	}
	void *page = NULL;
	int ws = net_stash_waiter(caller_envid, &page);
	if (ws < 0) {
		ipc_send(caller_envid, (u_int)ws, 0, 0);
		return;
	}
	u->recv_wait_slot = ws;
}

int udp_sock_close(int idx) {
	if (idx < 0 || idx >= NUDP || !udps[idx].used) {
		return -E_INVAL;
	}
	struct UdpPcb *u = &udps[idx];
	struct PktBuf *p = u->rx_head;
	while (p) {
		struct PktBuf *nx = p->next;
		pkt_free(p);
		p = nx;
	}
	if (u->recv_wait_slot >= 0) {
		int ws = u->recv_wait_slot;
		u->recv_wait_slot = -1;
		net_wake_waiter(ws, 0);
	}
	memset(u, 0, sizeof(*u));
	u->recv_wait_slot = -1;
	return 0;
}
