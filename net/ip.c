#include "net.h"

static uint16_t ip_next_id = 1;
static struct PktBuf *loop_head;
static struct PktBuf *loop_tail;

static int is_loopback_ip(uint32_t host_ip) {
	return ((host_ip >> 24) == 127) || (host_ip == net_cfg.ip);
}

void ip_drain_loopback(void) {
	while (loop_head) {
		struct PktBuf *p = loop_head;
		loop_head = p->next;
		if (!loop_head) {
			loop_tail = NULL;
		}
		p->next = NULL;
		ip_input(p);
	}
}

void ip_input(struct PktBuf *pkt) {
	if (pkt->len < sizeof(struct IpHdr)) {
		pkt_free(pkt);
		return;
	}
	struct IpHdr *iph = (struct IpHdr *)pkt->data;
	u_int ver = iph->ver_ihl >> 4;
	u_int ihl = (iph->ver_ihl & 0x0FU) * 4U;
	if (ver != 4 || ihl < 20 || pkt->len < ihl) {
		pkt_free(pkt);
		return;
	}

	u_int tot_len = ntohs(iph->tot_len);
	if (tot_len < ihl || tot_len > pkt->len) {
		pkt_free(pkt);
		return;
	}

	/* Step 1: Trim pkt->len to 'tot_len' to strip trailing Ethernet zero-padding (otherwise
	 *         TCP/UDP pseudo-header checksums on <60B frames will fail!).
	 * Step 2: Verify IPv4 header checksum inet_cksum(iph, ihl) == 0, drop fragmented packets
	 *         ((ntohs(iph->frag_off) & 0x3FFFU) != 0), and check destination IP is for us
	 *         (net_cfg.ip, 127.0.0.0/8, or broadcast).
	 * Step 3: Pull 'ihl' bytes via pkt_pull(pkt, ihl) and dispatch by iph->proto to
	 *         icmp_input(pkt, src_ip, ttl), udp_input(pkt, src_ip), or tcp_input(pkt, src_ip)
	 *         (freeing pkt on unknown protocol or dropped packet).
	 */
	/* Exercise EL5.4: Your code here. (1/2) */
	pkt_free(pkt);
}

int ip_output(struct PktBuf *pkt, uint32_t dst_host_ip, uint8_t proto) {
	uint32_t src_host_ip = ((dst_host_ip >> 24) == 127) ? INADDR_LOOPBACK : net_cfg.ip;

	struct IpHdr *iph = (struct IpHdr *)pkt_push(pkt, sizeof(struct IpHdr));
	iph->ver_ihl  = 0x45;
	iph->tos      = 0;
	iph->tot_len  = htons((uint16_t)pkt->len);
	iph->id       = htons(ip_next_id++);
	iph->frag_off = htons(0x4000U); /* DF */
	iph->ttl      = 64;
	iph->proto    = proto;
	iph->cksum    = 0;
	iph->src_ip   = htonl(src_host_ip);
	iph->dst_ip   = htonl(dst_host_ip);
	iph->cksum    = inet_cksum(iph, sizeof(struct IpHdr));

	if (is_loopback_ip(dst_host_ip)) {
		pkt->next = NULL;
		if (loop_tail) {
			loop_tail->next = pkt;
			loop_tail = pkt;
		} else {
			loop_head = loop_tail = pkt;
		}
		net_cfg.tx_pkts++;
		net_cfg.tx_bytes += pkt->len;
		net_cfg.rx_pkts++;
		net_cfg.rx_bytes += pkt->len;
		return 0;
	}

	uint32_t next_hop = ((dst_host_ip & net_cfg.netmask) == (net_cfg.ip & net_cfg.netmask))
				? dst_host_ip
				: net_cfg.gateway;
	return arp_output_ip(next_hop, pkt);
}
