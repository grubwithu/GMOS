#include "net.h"

#define ARP_TABLE_SIZE 16
#define ARP_TTL_TICKS  6000 /* 60s at 10ms/tick */
#define ARP_RETRY_TICKS 50  /* retry ARP request every 500ms */

enum {
	ARP_FREE     = 0,
	ARP_PENDING  = 1,
	ARP_RESOLVED = 2,
};

struct ArpEntry {
	int state;
	uint32_t ip; /* host byte order */
	uint8_t  mac[ETH_ALEN];
	uint32_t updated_tick;
	int retries;
	struct PktBuf *pending_head;
	struct PktBuf *pending_tail;
	int pending_cnt;
};

static struct ArpEntry arp_tab[ARP_TABLE_SIZE];
static const uint8_t bcast_mac[ETH_ALEN] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

void arp_init(void) {
	memset(arp_tab, 0, sizeof(arp_tab));
}

static void free_pending_list(struct ArpEntry *e) {
	struct PktBuf *p = e->pending_head;
	while (p) {
		struct PktBuf *nx = p->next;
		pkt_free(p);
		p = nx;
	}
	e->pending_head = NULL;
	e->pending_tail = NULL;
	e->pending_cnt = 0;
}

static void send_arp_packet(uint16_t oper, const uint8_t dst_eth[ETH_ALEN],
			    const uint8_t target_tha[ETH_ALEN], uint32_t target_host_ip) {
	struct PktBuf *pkt = pkt_alloc();
	if (!pkt) {
		return;
	}
	struct ArpPkt *ap = (struct ArpPkt *)pkt_put(pkt, sizeof(struct ArpPkt));
	ap->htype = htons(1);
	ap->ptype = htons(ETH_TYPE_IP);
	ap->hlen  = ETH_ALEN;
	ap->plen  = 4;
	ap->oper  = htons(oper);
	memcpy(ap->sha, net_cfg.mac, ETH_ALEN);
	ap->spa = htonl(net_cfg.ip);
	memcpy(ap->tha, target_tha, ETH_ALEN);
	ap->tpa = htonl(target_host_ip);

	eth_output(pkt, dst_eth, ETH_TYPE_ARP);
}

static void send_arp_request(uint32_t target_host_ip) {
	static const uint8_t zero_mac[ETH_ALEN] = {0, 0, 0, 0, 0, 0};
	send_arp_packet(ARP_OP_REQ, bcast_mac, zero_mac, target_host_ip);
}

static struct ArpEntry *arp_find(uint32_t host_ip) {
	for (int i = 0; i < ARP_TABLE_SIZE; i++) {
		if (arp_tab[i].state != ARP_FREE && arp_tab[i].ip == host_ip) {
			return &arp_tab[i];
		}
	}
	return NULL;
}

static struct ArpEntry *arp_alloc_slot(uint32_t host_ip) {
	int victim = -1;
	uint32_t oldest = 0xFFFFFFFFU;
	for (int i = 0; i < ARP_TABLE_SIZE; i++) {
		if (arp_tab[i].state == ARP_FREE) {
			victim = i;
			break;
		}
		if (arp_tab[i].updated_tick < oldest) {
			oldest = arp_tab[i].updated_tick;
			victim = i;
		}
	}
	struct ArpEntry *e = &arp_tab[victim];
	free_pending_list(e);
	memset(e, 0, sizeof(*e));
	e->ip = host_ip;
	e->updated_tick = net_cfg.ticks;
	return e;
}

static void arp_learn(uint32_t sender_ip, const uint8_t sender_mac[ETH_ALEN]) {
	if (sender_ip == 0) {
		return;
	}
	struct ArpEntry *e = arp_find(sender_ip);
	if (!e) {
		e = arp_alloc_slot(sender_ip);
	}
	memcpy(e->mac, sender_mac, ETH_ALEN);
	e->state = ARP_RESOLVED;
	e->updated_tick = net_cfg.ticks;
	e->retries = 0;

	/* Flush all queued IP packets waiting for this ARP entry! */
	struct PktBuf *p = e->pending_head;
	e->pending_head = NULL;
	e->pending_tail = NULL;
	e->pending_cnt = 0;
	while (p) {
		struct PktBuf *nx = p->next;
		p->next = NULL;
		eth_output(p, e->mac, ETH_TYPE_IP);
		p = nx;
	}
}

void arp_input(struct PktBuf *pkt) {
	if (pkt->len < sizeof(struct ArpPkt)) {
		pkt_free(pkt);
		return;
	}
	struct ArpPkt *ap = (struct ArpPkt *)pkt->data;
	if (ntohs(ap->htype) != 1 || ntohs(ap->ptype) != ETH_TYPE_IP ||
	    ap->hlen != ETH_ALEN || ap->plen != 4) {
		pkt_free(pkt);
		return;
	}

	uint32_t spa = ntohl(ap->spa);
	uint32_t tpa = ntohl(ap->tpa);
	uint16_t oper = ntohs(ap->oper);

	arp_learn(spa, ap->sha);

	if (oper == ARP_OP_REQ && tpa == net_cfg.ip) {
		send_arp_packet(ARP_OP_REPLY, ap->sha, ap->sha, spa);
	}
	pkt_free(pkt);
}

int arp_output_ip(uint32_t next_hop_ip, struct PktBuf *pkt) {
	if (next_hop_ip == 0xFFFFFFFFU || (next_hop_ip & ~net_cfg.netmask) == ~net_cfg.netmask) {
		return eth_output(pkt, bcast_mac, ETH_TYPE_IP);
	}

	struct ArpEntry *e = arp_find(next_hop_ip);
	if (e && e->state == ARP_RESOLVED) {
		return eth_output(pkt, e->mac, ETH_TYPE_IP);
	}

	if (!e) {
		e = arp_alloc_slot(next_hop_ip);
		e->state = ARP_PENDING;
		e->updated_tick = net_cfg.ticks;
		e->retries = 0;
		send_arp_request(next_hop_ip);
	}

	/* Queue pending packet (cap at 8 per entry to avoid exhausting PktBuf pool) */
	if (e->pending_cnt >= 8) {
		struct PktBuf *old = e->pending_head;
		e->pending_head = old->next;
		if (!e->pending_head) {
			e->pending_tail = NULL;
		}
		e->pending_cnt--;
		pkt_free(old);
	}
	pkt->next = NULL;
	if (e->pending_tail) {
		e->pending_tail->next = pkt;
		e->pending_tail = pkt;
	} else {
		e->pending_head = e->pending_tail = pkt;
	}
	e->pending_cnt++;
	return 0;
}

void arp_tick(void) {
	for (int i = 0; i < ARP_TABLE_SIZE; i++) {
		struct ArpEntry *e = &arp_tab[i];
		if (e->state == ARP_PENDING) {
			if (net_cfg.ticks - e->updated_tick >= ARP_RETRY_TICKS) {
				if (e->retries >= 4) {
					free_pending_list(e);
					e->state = ARP_FREE;
				} else {
					e->retries++;
					e->updated_tick = net_cfg.ticks;
					send_arp_request(e->ip);
				}
			}
		} else if (e->state == ARP_RESOLVED) {
			if (net_cfg.ticks - e->updated_tick >= ARP_TTL_TICKS) {
				free_pending_list(e);
				e->state = ARP_FREE;
			}
		}
	}
}
