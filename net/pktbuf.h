#ifndef _NET_PKTBUF_H_
#define _NET_PKTBUF_H_

#include <types.h>

#define PKT_POOL_SIZE 128
#define PKT_BUF_SIZE  2048
#define PKT_HEADROOM  128

struct PktBuf {
	u_char storage[PKT_BUF_SIZE];
	u_char *data;
	u_int len;
	u_int in_use;
	struct PktBuf *next;
};

void pkt_init(void);
struct PktBuf *pkt_alloc(void);
struct PktBuf *pkt_clone(const struct PktBuf *src);
void pkt_free(struct PktBuf *pkt);

u_char *pkt_push(struct PktBuf *pkt, u_int hdr_len);
u_char *pkt_pull(struct PktBuf *pkt, u_int hdr_len);
u_char *pkt_put(struct PktBuf *pkt, u_int tail_len);

u_int pkt_free_count(void);

#endif
