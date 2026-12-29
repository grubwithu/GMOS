#include "net.h"

#define MAX_PING_WAITERS 8

struct PingWaiter {
	int used;
	int wait_slot;
	uint32_t dst_ip;
	uint16_t id;
	uint16_t seq;
	uint64_t sent_usec;
	uint32_t expire_tick;
};

static struct PingWaiter ping_waiters[MAX_PING_WAITERS];

void icmp_init(void) {
	memset(ping_waiters, 0, sizeof(ping_waiters));
}

void icmp_input(struct PktBuf *pkt, uint32_t src_ip, uint8_t ttl) {
	if (pkt->len < sizeof(struct IcmpHdr)) {
		pkt_free(pkt);
		return;
	}
	if (inet_cksum(pkt->data, pkt->len) != 0) {
		pkt_free(pkt);
		return;
	}

	struct IcmpHdr *ic = (struct IcmpHdr *)pkt->data;
	if (ic->type == ICMP_ECHO_REQUEST) {
		/* Reply with ICMP Echo Reply preserving id, seq, and payload */
		struct PktBuf *rep = pkt_alloc();
		if (rep) {
			u_char *dst = pkt_put(rep, pkt->len);
			memcpy(dst, pkt->data, pkt->len);
			struct IcmpHdr *ric = (struct IcmpHdr *)dst;
			ric->type  = ICMP_ECHO_REPLY;
			ric->code  = 0;
			ric->cksum = 0;
			ric->cksum = inet_cksum(dst, rep->len);
			ip_output(rep, src_ip, IPPROTO_ICMP);
		}
		pkt_free(pkt);
		return;
	}

	if (ic->type == ICMP_ECHO_REPLY) {
		uint16_t id  = ntohs(ic->id);
		uint16_t seq = ntohs(ic->seq);
		uint64_t now = net_time_usec();

		for (int i = 0; i < MAX_PING_WAITERS; i++) {
			struct PingWaiter *w = &ping_waiters[i];
			if (w->used && w->id == id && w->seq == seq) {
				struct Netreq_ping *rq =
				    (struct Netreq_ping *)net_waiter_page(w->wait_slot);
				if (rq) {
					uint64_t dt = (now >= w->sent_usec) ? (now - w->sent_usec) : 0;
					rq->rtt_usec = (uint32_t)dt;
					rq->ttl = ttl;
				}
				int ws = w->wait_slot;
				w->used = 0;
				net_wake_waiter(ws, 0);
				break;
			}
		}
	}

	pkt_free(pkt);
}

void icmp_serve_ping(u_int caller_envid, struct Netreq_ping *rq) {
	int slot = -1;
	for (int i = 0; i < MAX_PING_WAITERS; i++) {
		if (!ping_waiters[i].used) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		ipc_send(caller_envid, (u_int)(-E_NO_MEM), 0, 0);
		return;
	}

	struct PktBuf *pkt = pkt_alloc();
	if (!pkt) {
		ipc_send(caller_envid, (u_int)(-E_NO_MEM), 0, 0);
		return;
	}

	void *stashed_page = NULL;
	int ws = net_stash_waiter(caller_envid, &stashed_page);
	if (ws < 0) {
		pkt_free(pkt);
		ipc_send(caller_envid, (u_int)ws, 0, 0);
		return;
	}

	u_int pay_len = rq->payload_len;
	if (pay_len > sizeof(rq->payload)) {
		pay_len = sizeof(rq->payload);
	}

	u_int tot = sizeof(struct IcmpHdr) + pay_len;
	u_char *buf = pkt_put(pkt, tot);
	struct IcmpHdr *ic = (struct IcmpHdr *)buf;
	ic->type  = ICMP_ECHO_REQUEST;
	ic->code  = 0;
	ic->cksum = 0;
	ic->id    = htons(rq->id);
	ic->seq   = htons(rq->seq);
	if (pay_len > 0) {
		memcpy(buf + sizeof(struct IcmpHdr), rq->payload, pay_len);
	}
	ic->cksum = inet_cksum(buf, tot);

	uint32_t timeout_ticks = (rq->timeout_ms > 0) ? ((rq->timeout_ms + 9) / 10) : 200;
	ping_waiters[slot].used        = 1;
	ping_waiters[slot].wait_slot   = ws;
	ping_waiters[slot].dst_ip      = rq->dst_ip;
	ping_waiters[slot].id          = rq->id;
	ping_waiters[slot].seq         = rq->seq;
	ping_waiters[slot].sent_usec   = net_time_usec();
	ping_waiters[slot].expire_tick = net_cfg.ticks + timeout_ticks;

	ip_output(pkt, rq->dst_ip, IPPROTO_ICMP);
}

void icmp_tick(void) {
	for (int i = 0; i < MAX_PING_WAITERS; i++) {
		struct PingWaiter *w = &ping_waiters[i];
		if (w->used && (int32_t)(net_cfg.ticks - w->expire_tick) >= 0) {
			int ws = w->wait_slot;
			w->used = 0;
			net_wake_waiter(ws, -E_TIMEOUT);
		}
	}
}
