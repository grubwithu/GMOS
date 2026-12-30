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
	/* Handle incoming ICMP Echo Request & Echo Reply:
	 * - Case ICMP_ECHO_REQUEST: allocate reply PktBuf of size pkt->len, copy header+payload,
	 *   set type = ICMP_ECHO_REPLY, code = 0, recompute cksum via inet_cksum(), and transmit
	 *   back to 'src_ip' via ip_output(rep, src_ip, IPPROTO_ICMP).
	 * - Case ICMP_ECHO_REPLY: match active ping_waiters[] by ntohs(ic->id) and ntohs(ic->seq);
	 *   store rtt_usec = net_time_usec() - w->sent_usec and ttl into
	 *   (struct Netreq_ping *)net_waiter_page(w->wait_slot), mark w->used = 0, and wake the
	 *   blocked ping client via net_wake_waiter(ws, 0)!
	 */
	/* Exercise EL5.4: Your code here. (2/2) */
	(void)ic;
	(void)src_ip;
	(void)ttl;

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
