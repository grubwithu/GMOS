#ifndef _NETREQ_H_
#define _NETREQ_H_

#include <stdint.h>
#include <types.h>

#define NET_SERV_ENVX 2

enum {
	NETREQ_IFCONFIG = 1,
	NETREQ_PING     = 2,
	NETREQ_SOCKET   = 3,
	NETREQ_BIND     = 4,
	NETREQ_LISTEN   = 5,
	NETREQ_ACCEPT   = 6,
	NETREQ_CONNECT  = 7,
	NETREQ_SEND     = 8,
	NETREQ_RECV     = 9,
	NETREQ_CLOSE    = 10,
};

#define NET_MAX_PAYLOAD 3840

struct NetIfInfo {
	uint8_t  mac[6];
	uint16_t link_up;
	uint32_t ip;       /* host byte order, e.g. 0x0A00020F = 10.0.2.15 */
	uint32_t netmask;
	uint32_t gateway;
	uint32_t dns;
	uint32_t rx_pkts;
	uint32_t tx_pkts;
	uint32_t rx_bytes;
	uint32_t tx_bytes;
	uint32_t pktbuf_free;
	uint32_t pktbuf_total;
	uint32_t irq;
};

struct Netreq_ping {
	uint32_t dst_ip;       /* host byte order */
	uint16_t id;
	uint16_t seq;
	uint32_t timeout_ms;
	/* Filled by net_serv on reply: */
	uint32_t rtt_usec;
	uint8_t  ttl;
	uint8_t  pad[3];
	uint16_t payload_len;
	u_char   payload[64];
};

struct Netreq_socket {
	int domain;
	int type;
	int protocol;
};

struct Netreq_addr {
	int      sockid;
	uint32_t ip;       /* host byte order (0 = INADDR_ANY) */
	uint16_t port;     /* host byte order */
	uint16_t backlog;
};

struct Netreq_io {
	int      sockid;
	uint32_t peer_ip;   /* host byte order (for sendto / recvfrom) */
	uint16_t peer_port; /* host byte order */
	uint16_t flags;
	uint32_t len;
	u_char   buf[NET_MAX_PAYLOAD];
};

struct Netreq_close {
	int sockid;
};

#endif
