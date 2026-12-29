#ifndef _NET_H_
#define _NET_H_

#include "pktbuf.h"
#include <lib.h>
#include <netreq.h>
#include <socket.h>

#define ETH_ALEN      6
#define ETH_TYPE_IP   0x0800
#define ETH_TYPE_ARP  0x0806

#define ARP_OP_REQ    1
#define ARP_OP_REPLY  2

#define ICMP_ECHO_REPLY   0
#define ICMP_ECHO_REQUEST 8

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10

struct EthHdr {
	uint8_t  dst[ETH_ALEN];
	uint8_t  src[ETH_ALEN];
	uint16_t ethertype;
} __attribute__((packed));

struct ArpPkt {
	uint16_t htype;
	uint16_t ptype;
	uint8_t  hlen;
	uint8_t  plen;
	uint16_t oper;
	uint8_t  sha[ETH_ALEN];
	uint32_t spa;
	uint8_t  tha[ETH_ALEN];
	uint32_t tpa;
} __attribute__((packed));

struct IpHdr {
	uint8_t  ver_ihl;
	uint8_t  tos;
	uint16_t tot_len;
	uint16_t id;
	uint16_t frag_off;
	uint8_t  ttl;
	uint8_t  proto;
	uint16_t cksum;
	uint32_t src_ip;
	uint32_t dst_ip;
} __attribute__((packed));

struct IcmpHdr {
	uint8_t  type;
	uint8_t  code;
	uint16_t cksum;
	uint16_t id;
	uint16_t seq;
} __attribute__((packed));

struct UdpHdr {
	uint16_t src_port;
	uint16_t dst_port;
	uint16_t len;
	uint16_t cksum;
} __attribute__((packed));

struct TcpHdr {
	uint16_t src_port;
	uint16_t dst_port;
	uint32_t seq;
	uint32_t ack;
	uint8_t  data_off;
	uint8_t  flags;
	uint16_t wnd;
	uint16_t cksum;
	uint16_t urg;
} __attribute__((packed));

struct NetConfig {
	uint8_t  mac[ETH_ALEN];
	uint16_t link_up;
	uint32_t ip;       /* host byte order: 10.0.2.15 */
	uint32_t netmask;  /* host byte order: 255.255.255.0 */
	uint32_t gateway;  /* host byte order: 10.0.2.2 */
	uint32_t dns;      /* host byte order: 10.0.2.3 */
	uint32_t irq;
	uint32_t rx_pkts;
	uint32_t tx_pkts;
	uint32_t rx_bytes;
	uint32_t tx_bytes;
	uint32_t ticks;    /* 10ms monotonic counter */
};

extern struct NetConfig net_cfg;

/* RFC 1071 ones'-complement checksum (returns network-byte-order uint16_t ready to store) */
static inline uint16_t inet_cksum(const void *data, u_int len) {
	const uint8_t *p = (const uint8_t *)data;
	uint32_t sum = 0;
	for (u_int i = 0; i + 1 < len; i += 2) {
		sum += ((uint32_t)p[i] << 8) | (uint32_t)p[i + 1];
	}
	if (len & 1) {
		sum += ((uint32_t)p[len - 1] << 8);
	}
	while (sum >> 16) {
		sum = (sum & 0xFFFFU) + (sum >> 16);
	}
	return htons((uint16_t)(~sum & 0xFFFFU));
}

static inline uint16_t inet_pseudo_cksum(uint32_t src_host_ip, uint32_t dst_host_ip,
					 uint8_t proto, const void *seg, u_int seg_len) {
	uint32_t sum = 0;
	sum += (src_host_ip >> 16) & 0xFFFFU;
	sum += src_host_ip & 0xFFFFU;
	sum += (dst_host_ip >> 16) & 0xFFFFU;
	sum += dst_host_ip & 0xFFFFU;
	sum += (uint32_t)proto;
	sum += seg_len;

	const uint8_t *p = (const uint8_t *)seg;
	for (u_int i = 0; i + 1 < seg_len; i += 2) {
		sum += ((uint32_t)p[i] << 8) | (uint32_t)p[i + 1];
	}
	if (seg_len & 1) {
		sum += ((uint32_t)p[seg_len - 1] << 8);
	}
	while (sum >> 16) {
		sum = (sum & 0xFFFFU) + (sum >> 16);
	}
	uint16_t res = (uint16_t)(~sum & 0xFFFFU);
	return htons(res);
}

/* serv.c helpers */
uint64_t net_time_usec(void);
int net_stash_waiter(u_int caller_envid, void **out_page);
void net_wake_waiter(int wait_slot, int retval);
void *net_waiter_page(int wait_slot);

/* virtio_net.c */
void virtio_net_init(void);
void virtio_net_poll_rx(void);
int virtio_net_tx(struct PktBuf *pkt);

/* eth.c */
void eth_input(struct PktBuf *pkt);
int eth_output(struct PktBuf *pkt, const uint8_t dst_mac[ETH_ALEN], uint16_t ethertype);

/* arp.c */
void arp_init(void);
void arp_input(struct PktBuf *pkt);
int arp_output_ip(uint32_t next_hop_ip, struct PktBuf *pkt);
void arp_tick(void);

/* ip.c */
void ip_input(struct PktBuf *pkt);
int ip_output(struct PktBuf *pkt, uint32_t dst_host_ip, uint8_t proto);
void ip_drain_loopback(void);

/* icmp.c */
void icmp_init(void);
void icmp_input(struct PktBuf *pkt, uint32_t src_ip, uint8_t ttl);
void icmp_serve_ping(u_int caller_envid, struct Netreq_ping *rq);
void icmp_tick(void);

/* Socket ID encoding: UDP sockets = 0x100 + idx, TCP sockets = 0x200 + idx */
#define SOCKID_IS_UDP(id) (((id) & 0xF00) == 0x100)
#define SOCKID_IS_TCP(id) (((id) & 0xF00) == 0x200)
#define SOCKID_IDX(id)    ((id) & 0xFF)
#define MAKE_UDP_ID(idx)  (0x100 | (idx))
#define MAKE_TCP_ID(idx)  (0x200 | (idx))

/* udp.c */
void udp_init(void);
void udp_input(struct PktBuf *pkt, uint32_t src_ip);
int udp_sock_open(void);
int udp_sock_bind(int idx, uint32_t ip, uint16_t port);
int udp_sock_connect(int idx, uint32_t dst_ip, uint16_t dst_port);
int udp_sock_send(int idx, const void *data, u_int len, uint32_t dst_ip, uint16_t dst_port);
void udp_sock_recv(int idx, u_int caller_envid, struct Netreq_io *rq);
int udp_sock_close(int idx);

/* tcp.c */
void tcp_init(void);
void tcp_input(struct PktBuf *pkt, uint32_t src_ip);
void tcp_tick(void);
int tcp_sock_open(void);
int tcp_sock_bind(int idx, uint32_t ip, uint16_t port);
int tcp_sock_listen(int idx, uint16_t backlog);
void tcp_sock_accept(int idx, u_int caller_envid, struct Netreq_addr *rq);
void tcp_sock_connect(int idx, u_int caller_envid, uint32_t dst_ip, uint16_t dst_port);
void tcp_sock_send(int idx, u_int caller_envid, struct Netreq_io *rq);
void tcp_sock_recv(int idx, u_int caller_envid, struct Netreq_io *rq);
int tcp_sock_close(int idx);

#endif
