#ifndef _USER_SOCKET_H_
#define _USER_SOCKET_H_

#include <netreq.h>
#include <stdint.h>
#include <types.h>

#define AF_INET     2
#define SOCK_STREAM 1
#define SOCK_DGRAM  2

#define IPPROTO_ICMP 1
#define IPPROTO_TCP  6
#define IPPROTO_UDP  17

#define INADDR_ANY      0x00000000U
#define INADDR_LOOPBACK 0x7F000001U

#define MKIP(a, b, c, d) \
	((((uint32_t)(a)&0xFFU) << 24) | (((uint32_t)(b)&0xFFU) << 16) | \
	 (((uint32_t)(c)&0xFFU) << 8)  | ((uint32_t)(d)&0xFFU))

static inline uint16_t htons(uint16_t v) {
	return (uint16_t)((v >> 8) | (v << 8));
}
static inline uint16_t ntohs(uint16_t v) {
	return htons(v);
}
static inline uint32_t htonl(uint32_t v) {
	return ((v >> 24) & 0x000000FFU) | ((v >> 8) & 0x0000FF00U) |
	       ((v << 8) & 0x00FF0000U)  | ((v << 24) & 0xFF000000U);
}
static inline uint32_t ntohl(uint32_t v) {
	return htonl(v);
}

struct sockaddr_in {
	uint16_t sin_family;
	uint16_t sin_port;   /* network byte order (use htons) */
	uint32_t sin_addr;   /* network byte order (use htonl or inet_addr) */
};

int socket(int domain, int type, int protocol);
int bind(int sockfd, const struct sockaddr_in *addr);
int listen(int sockfd, int backlog);
int accept(int sockfd, struct sockaddr_in *peer_out);
int connect(int sockfd, const struct sockaddr_in *addr);
int send(int sockfd, const void *buf, u_int len, int flags);
int recv(int sockfd, void *buf, u_int len, int flags);
int sendto(int sockfd, const void *buf, u_int len, int flags, const struct sockaddr_in *dest);
int recvfrom(int sockfd, void *buf, u_int len, int flags, struct sockaddr_in *src_out);

/* Parse dotted quad "10.0.2.2" into network-byte-order IPv4; returns 0xFFFFFFFF on error */
int inet_aton_be(const char *cp, uint32_t *out_be);
uint32_t inet_addr(const char *cp);
void format_ip_host(uint32_t host_ip, char *out);

/* Low-level helpers for ifconfig & ping */
int netipc_ifconfig(struct NetIfInfo *out);
int netipc_ping(uint32_t dst_host_ip, uint16_t id, uint16_t seq, uint32_t timeout_ms,
		uint32_t *out_rtt_usec, uint8_t *out_ttl);

#endif
