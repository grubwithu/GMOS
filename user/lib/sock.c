#include <env.h>
#include <fd.h>
#include <lib.h>
#include <mmu.h>
#include <netreq.h>
#include <socket.h>

static u_char netipcbuf[BY2PG] __attribute__((aligned(BY2PG)));

static int netipc(u_int req_type) {
	u_int net_envid = envs[NET_SERV_ENVX].env_id;
	if (net_envid == 0 || envs[NET_SERV_ENVX].env_status == ENV_FREE) {
		return -E_BAD_ENV;
	}
	ipc_send(net_envid, req_type, netipcbuf, PTE_D | PTE_V | PTE_U | PTE_R | PTE_W);
	u_int whom = 0;
	return (int)ipc_recv(&whom, 0, 0);
}

static int sock_read(struct Fd *fd, void *buf, u_int n, u_int offset) {
	(void)offset;
	struct Sockfd *sf = (struct Sockfd *)fd;
	if (n == 0) {
		return 0;
	}
	if (n > NET_MAX_PAYLOAD) {
		n = NET_MAX_PAYLOAD;
	}
	struct Netreq_io *rq = (struct Netreq_io *)netipcbuf;
	rq->sockid = sf->s_sockid;
	rq->peer_ip = 0;
	rq->peer_port = 0;
	rq->flags = 0;
	rq->len = n;
	int r = netipc(NETREQ_RECV);
	if (r > 0) {
		if ((u_int)r > n) {
			r = (int)n;
		}
		memcpy(buf, rq->buf, (size_t)r);
	}
	return r;
}

static int sock_write(struct Fd *fd, const void *buf, u_int n, u_int offset) {
	(void)offset;
	struct Sockfd *sf = (struct Sockfd *)fd;
	const u_char *p = (const u_char *)buf;
	u_int sent = 0;
	while (sent < n) {
		u_int chunk = n - sent;
		if (chunk > NET_MAX_PAYLOAD) {
			chunk = NET_MAX_PAYLOAD;
		}
		struct Netreq_io *rq = (struct Netreq_io *)netipcbuf;
		rq->sockid = sf->s_sockid;
		rq->peer_ip = 0;
		rq->peer_port = 0;
		rq->flags = 0;
		rq->len = chunk;
		memcpy(rq->buf, p + sent, chunk);
		int r = netipc(NETREQ_SEND);
		if (r < 0) {
			return (sent > 0) ? (int)sent : r;
		}
		if (r == 0) {
			break;
		}
		sent += (u_int)r;
		if (sf->s_type == SOCK_DGRAM) {
			break;
		}
	}
	return (int)sent;
}

static int sock_close(struct Fd *fd) {
	/* Only close underlying PCB/TCB in net_serv when last dup'd fd reference closes */
	if (pageref(fd) <= 1) {
		struct Sockfd *sf = (struct Sockfd *)fd;
		struct Netreq_close *rq = (struct Netreq_close *)netipcbuf;
		rq->sockid = sf->s_sockid;
		return netipc(NETREQ_CLOSE);
	}
	return 0;
}

static int sock_stat(struct Fd *fd, struct Stat *st) {
	(void)fd;
	strcpy(st->st_name, "<socket>");
	st->st_size = 0;
	st->st_isdir = 0;
	return 0;
}

struct Dev devsock = {
	.dev_id = 's',
	.dev_name = "sock",
	.dev_read = sock_read,
	.dev_write = sock_write,
	.dev_close = sock_close,
	.dev_stat = sock_stat,
};

static int wrap_sockid_as_fd(int sockid, int type) {
	struct Fd *fd;
	int r;
	if ((r = fd_alloc(&fd)) < 0) {
		return r;
	}
	if ((r = syscall_mem_alloc(0, fd, PTE_U | PTE_R | PTE_W | PTE_D | PTE_LIBRARY)) < 0) {
		return r;
	}
	struct Sockfd *sf = (struct Sockfd *)fd;
	sf->s_fd.fd_dev_id = devsock.dev_id;
	sf->s_fd.fd_offset = 0;
	sf->s_fd.fd_omode = O_RDWR;
	sf->s_sockid = sockid;
	sf->s_type = type;
	return fd2num(fd);
}

static int lookup_sockfd(int fdnum, struct Sockfd **out) {
	struct Fd *fd;
	int r = fd_lookup(fdnum, &fd);
	if (r < 0) {
		return r;
	}
	if (fd->fd_dev_id != devsock.dev_id) {
		return -E_INVAL;
	}
	*out = (struct Sockfd *)fd;
	return 0;
}

int socket(int domain, int type, int protocol) {
	struct Netreq_socket *rq = (struct Netreq_socket *)netipcbuf;
	rq->domain = domain;
	rq->type = type;
	rq->protocol = protocol;
	int sockid = netipc(NETREQ_SOCKET);
	if (sockid < 0) {
		return sockid;
	}
	int fdnum = wrap_sockid_as_fd(sockid, type);
	if (fdnum < 0) {
		struct Netreq_close *crq = (struct Netreq_close *)netipcbuf;
		crq->sockid = sockid;
		netipc(NETREQ_CLOSE);
	}
	return fdnum;
}

int bind(int sockfd, const struct sockaddr_in *addr) {
	struct Sockfd *sf;
	int r = lookup_sockfd(sockfd, &sf);
	if (r < 0 || !addr) {
		return (r < 0) ? r : -E_INVAL;
	}
	struct Netreq_addr *rq = (struct Netreq_addr *)netipcbuf;
	rq->sockid = sf->s_sockid;
	rq->ip = ntohl(addr->sin_addr);
	rq->port = ntohs(addr->sin_port);
	rq->backlog = 0;
	return netipc(NETREQ_BIND);
}

int listen(int sockfd, int backlog) {
	struct Sockfd *sf;
	int r = lookup_sockfd(sockfd, &sf);
	if (r < 0) {
		return r;
	}
	struct Netreq_addr *rq = (struct Netreq_addr *)netipcbuf;
	rq->sockid = sf->s_sockid;
	rq->ip = 0;
	rq->port = 0;
	rq->backlog = (uint16_t)((backlog > 0) ? backlog : 4);
	return netipc(NETREQ_LISTEN);
}

int accept(int sockfd, struct sockaddr_in *peer_out) {
	struct Sockfd *sf;
	int r = lookup_sockfd(sockfd, &sf);
	if (r < 0) {
		return r;
	}
	struct Netreq_addr *rq = (struct Netreq_addr *)netipcbuf;
	rq->sockid = sf->s_sockid;
	rq->ip = 0;
	rq->port = 0;
	int newsock = netipc(NETREQ_ACCEPT);
	if (newsock < 0) {
		return newsock;
	}
	if (peer_out) {
		peer_out->sin_family = AF_INET;
		peer_out->sin_addr = htonl(rq->ip);
		peer_out->sin_port = htons(rq->port);
	}
	int newfd = wrap_sockid_as_fd(newsock, SOCK_STREAM);
	if (newfd < 0) {
		struct Netreq_close *crq = (struct Netreq_close *)netipcbuf;
		crq->sockid = newsock;
		netipc(NETREQ_CLOSE);
	}
	return newfd;
}

int connect(int sockfd, const struct sockaddr_in *addr) {
	struct Sockfd *sf;
	int r = lookup_sockfd(sockfd, &sf);
	if (r < 0 || !addr) {
		return (r < 0) ? r : -E_INVAL;
	}
	struct Netreq_addr *rq = (struct Netreq_addr *)netipcbuf;
	rq->sockid = sf->s_sockid;
	rq->ip = ntohl(addr->sin_addr);
	rq->port = ntohs(addr->sin_port);
	return netipc(NETREQ_CONNECT);
}

int send(int sockfd, const void *buf, u_int len, int flags) {
	(void)flags;
	return write(sockfd, buf, len);
}

int recv(int sockfd, void *buf, u_int len, int flags) {
	(void)flags;
	return read(sockfd, buf, len);
}

int sendto(int sockfd, const void *buf, u_int len, int flags, const struct sockaddr_in *dest) {
	struct Sockfd *sf;
	int r = lookup_sockfd(sockfd, &sf);
	if (r < 0) {
		return r;
	}
	if (len > NET_MAX_PAYLOAD) {
		len = NET_MAX_PAYLOAD;
	}
	struct Netreq_io *rq = (struct Netreq_io *)netipcbuf;
	rq->sockid = sf->s_sockid;
	rq->peer_ip = dest ? ntohl(dest->sin_addr) : 0;
	rq->peer_port = dest ? ntohs(dest->sin_port) : 0;
	rq->flags = (uint16_t)flags;
	rq->len = len;
	if (len > 0) {
		memcpy(rq->buf, buf, len);
	}
	return netipc(NETREQ_SEND);
}

int recvfrom(int sockfd, void *buf, u_int len, int flags, struct sockaddr_in *src_out) {
	struct Sockfd *sf;
	int r = lookup_sockfd(sockfd, &sf);
	if (r < 0) {
		return r;
	}
	u_int ask = (len > NET_MAX_PAYLOAD) ? NET_MAX_PAYLOAD : len;
	struct Netreq_io *rq = (struct Netreq_io *)netipcbuf;
	rq->sockid = sf->s_sockid;
	rq->peer_ip = 0;
	rq->peer_port = 0;
	rq->flags = (uint16_t)flags;
	rq->len = ask;
	int got = netipc(NETREQ_RECV);
	if (got >= 0) {
		if ((u_int)got > ask) {
			got = (int)ask;
		}
		if (got > 0) {
			memcpy(buf, rq->buf, (size_t)got);
		}
		if (src_out) {
			src_out->sin_family = AF_INET;
			src_out->sin_addr = htonl(rq->peer_ip);
			src_out->sin_port = htons(rq->peer_port);
		}
	}
	return got;
}

int inet_aton_be(const char *cp, uint32_t *out_be) {
	if (!cp) {
		return 0;
	}
	uint32_t parts[4] = {0, 0, 0, 0};
	int idx = 0;
	int has_digit = 0;

	while (*cp) {
		if (*cp >= '0' && *cp <= '9') {
			parts[idx] = parts[idx] * 10U + (uint32_t)(*cp - '0');
			if (parts[idx] > 255U) {
				return 0;
			}
			has_digit = 1;
			cp++;
		} else if (*cp == '.') {
			if (!has_digit || idx >= 3) {
				return 0;
			}
			idx++;
			has_digit = 0;
			cp++;
		} else {
			return 0;
		}
	}
	if (idx != 3 || !has_digit) {
		return 0;
	}
	uint32_t host = MKIP(parts[0], parts[1], parts[2], parts[3]);
	*out_be = htonl(host);
	return 1;
}

uint32_t inet_addr(const char *cp) {
	uint32_t be = 0xFFFFFFFFU;
	if (!inet_aton_be(cp, &be)) {
		return 0xFFFFFFFFU;
	}
	return be;
}

static int u8_to_dec(u_int v, char *dst) {
	int n = 0;
	if (v >= 100) {
		dst[n++] = (char)('0' + (v / 100));
		v %= 100;
		dst[n++] = (char)('0' + (v / 10));
		dst[n++] = (char)('0' + (v % 10));
	} else if (v >= 10) {
		dst[n++] = (char)('0' + (v / 10));
		dst[n++] = (char)('0' + (v % 10));
	} else {
		dst[n++] = (char)('0' + v);
	}
	return n;
}

void format_ip_host(uint32_t ip, char *out) {
	int p = 0;
	p += u8_to_dec((ip >> 24) & 0xFFU, out + p);
	out[p++] = '.';
	p += u8_to_dec((ip >> 16) & 0xFFU, out + p);
	out[p++] = '.';
	p += u8_to_dec((ip >> 8) & 0xFFU, out + p);
	out[p++] = '.';
	p += u8_to_dec(ip & 0xFFU, out + p);
	out[p] = '\0';
}

int netipc_ifconfig(struct NetIfInfo *out) {
	memset(netipcbuf, 0, sizeof(*out));
	int r = netipc(NETREQ_IFCONFIG);
	if (r < 0) {
		return r;
	}
	memcpy(out, netipcbuf, sizeof(*out));
	return 0;
}

int netipc_ping(uint32_t dst_host_ip, uint16_t id, uint16_t seq, uint32_t timeout_ms,
		uint32_t *out_rtt_usec, uint8_t *out_ttl) {
	struct Netreq_ping *rq = (struct Netreq_ping *)netipcbuf;
	memset(rq, 0, sizeof(*rq));
	rq->dst_ip = dst_host_ip;
	rq->id = id;
	rq->seq = seq;
	rq->timeout_ms = timeout_ms;
	rq->payload_len = 32;
	for (u_int i = 0; i < rq->payload_len; i++) {
		rq->payload[i] = (u_char)('A' + (i % 26));
	}
	int r = netipc(NETREQ_PING);
	if (r < 0) {
		return r;
	}
	if (out_rtt_usec) {
		*out_rtt_usec = rq->rtt_usec;
	}
	if (out_ttl) {
		*out_ttl = rq->ttl;
	}
	return 0;
}
