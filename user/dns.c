#include <lib.h>

struct DnsHdr {
	uint16_t id;
	uint16_t flags;
	uint16_t qdcount;
	uint16_t ancount;
	uint16_t nscount;
	uint16_t arcount;
} __attribute__((packed));

static int encode_qname(const char *host, u_char *out, int max_out) {
	int pos = 0;
	const char *p = host;
	while (*p) {
		const char *dot = p;
		while (*dot && *dot != '.') {
			dot++;
		}
		int llen = (int)(dot - p);
		if (llen <= 0 || llen > 63 || pos + 1 + llen + 1 >= max_out) {
			return -1;
		}
		out[pos++] = (u_char)llen;
		memcpy(out + pos, p, (size_t)llen);
		pos += llen;
		p = (*dot == '.') ? (dot + 1) : dot;
	}
	out[pos++] = 0;
	return pos;
}

static int skip_dns_name(const u_char *pkt, int plen, int off) {
	int steps = 0;
	while (off < plen && steps < 64) {
		u_char c = pkt[off];
		if (c == 0) {
			return off + 1;
		}
		if ((c & 0xC0) == 0xC0) {
			return (off + 2 <= plen) ? (off + 2) : -1;
		}
		off += 1 + c;
		steps++;
	}
	return -1;
}

int main(int argc, char **argv) {
	if (argc < 2 || argc > 3) {
		printf("usage: dns <hostname> [dns_server_ip]\n");
		return 1;
	}

	const char *hostname = argv[1];
	const char *server_s = (argc == 3) ? argv[2] : "10.0.2.3";

	if (strcmp(hostname, "localhost") == 0) {
		printf("localhost -> 127.0.0.1\n");
		return 0;
	}

	uint32_t srv_be = 0;
	if (!inet_aton_be(server_s, &srv_be)) {
		printf("dns: invalid server IP '%s'\n", server_s);
		return 1;
	}

	u_char qbuf[512];
	memset(qbuf, 0, sizeof(qbuf));
	struct DnsHdr *dh = (struct DnsHdr *)qbuf;
	uint16_t txid = (uint16_t)(0x4321U ^ (env->env_id & 0xFFFFU));
	dh->id      = htons(txid);
	dh->flags   = htons(0x0100U); /* Standard query, recursion desired */
	dh->qdcount = htons(1);

	int qlen = encode_qname(hostname, qbuf + sizeof(struct DnsHdr), 300);
	if (qlen < 0) {
		printf("dns: invalid hostname '%s'\n", hostname);
		return 1;
	}
	int pos = (int)sizeof(struct DnsHdr) + qlen;
	qbuf[pos++] = 0; qbuf[pos++] = 1; /* QTYPE = A */
	qbuf[pos++] = 0; qbuf[pos++] = 1; /* QCLASS = IN */

	int s = socket(AF_INET, SOCK_DGRAM, 0);
	if (s < 0) {
		printf("dns: socket failed: %d\n", s);
		return 1;
	}

	struct sockaddr_in dst;
	dst.sin_family = AF_INET;
	dst.sin_port   = htons(53);
	dst.sin_addr   = srv_be;

	if (sendto(s, qbuf, (u_int)pos, 0, &dst) < 0) {
		printf("dns: sendto failed\n");
		close(s);
		return 1;
	}

	u_char rbuf[512];
	struct sockaddr_in from;
	int n = recvfrom(s, rbuf, sizeof(rbuf), 0, &from);
	close(s);
	if (n < (int)sizeof(struct DnsHdr)) {
		printf("dns: short response (%d)\n", n);
		return 1;
	}

	struct DnsHdr *rh = (struct DnsHdr *)rbuf;
	uint16_t rflags = ntohs(rh->flags);
	uint16_t rcode  = rflags & 0x000FU;
	uint16_t qdc    = ntohs(rh->qdcount);
	uint16_t anc    = ntohs(rh->ancount);

	if (rcode != 0) {
		printf("dns: server %s returned RCODE=%u for '%s'\n", server_s, rcode, hostname);
		return 1;
	}

	int off = (int)sizeof(struct DnsHdr);
	for (u_int i = 0; i < qdc; i++) {
		off = skip_dns_name(rbuf, n, off);
		if (off < 0 || off + 4 > n) {
			printf("dns: malformed question section\n");
			return 1;
		}
		off += 4;
	}

	int found = 0;
	for (u_int i = 0; i < anc; i++) {
		off = skip_dns_name(rbuf, n, off);
		if (off < 0 || off + 10 > n) {
			break;
		}
		uint16_t atype = ((uint16_t)rbuf[off] << 8) | rbuf[off + 1];
		uint16_t rdlen = ((uint16_t)rbuf[off + 8] << 8) | rbuf[off + 9];
		off += 10;
		if (off + rdlen > n) {
			break;
		}
		if (atype == 1 && rdlen == 4) {
			uint32_t hip = MKIP(rbuf[off], rbuf[off + 1], rbuf[off + 2], rbuf[off + 3]);
			char ips[20];
			format_ip_host(hip, ips);
			printf("%s -> %s\n", hostname, ips);
			found++;
		}
		off += rdlen;
	}

	if (found == 0) {
		printf("dns: no IPv4 A records found for '%s'\n", hostname);
		return 1;
	}
	return 0;
}
