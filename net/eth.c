#include "net.h"

static int mac_is_bcast(const uint8_t m[ETH_ALEN]) {
	return (m[0] & m[1] & m[2] & m[3] & m[4] & m[5]) == 0xFF;
}

static int mac_eq(const uint8_t a[ETH_ALEN], const uint8_t b[ETH_ALEN]) {
	for (int i = 0; i < ETH_ALEN; i++) {
		if (a[i] != b[i]) {
			return 0;
		}
	}
	return 1;
}

void eth_input(struct PktBuf *pkt) {
	if (pkt->len < sizeof(struct EthHdr)) {
		pkt_free(pkt);
		return;
	}
	struct EthHdr *eh = (struct EthHdr *)pkt_pull(pkt, sizeof(struct EthHdr));
	if (!mac_is_bcast(eh->dst) && !mac_eq(eh->dst, net_cfg.mac)) {
		pkt_free(pkt);
		return;
	}

	uint16_t etype = ntohs(eh->ethertype);
	if (etype == ETH_TYPE_ARP) {
		arp_input(pkt);
	} else if (etype == ETH_TYPE_IP) {
		ip_input(pkt);
	} else {
		pkt_free(pkt);
	}
}

int eth_output(struct PktBuf *pkt, const uint8_t dst_mac[ETH_ALEN], uint16_t ethertype) {
	struct EthHdr *eh = (struct EthHdr *)pkt_push(pkt, sizeof(struct EthHdr));
	memcpy(eh->dst, dst_mac, ETH_ALEN);
	memcpy(eh->src, net_cfg.mac, ETH_ALEN);
	eh->ethertype = htons(ethertype);
	return virtio_net_tx(pkt);
}
