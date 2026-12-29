#include "pktbuf.h"
#include <lib.h>

static struct PktBuf pool[PKT_POOL_SIZE];
static struct PktBuf *free_head;
static u_int free_cnt;

void pkt_init(void) {
	free_head = NULL;
	free_cnt = 0;
	for (int i = PKT_POOL_SIZE - 1; i >= 0; i--) {
		pool[i].in_use = 0;
		pool[i].data = pool[i].storage + PKT_HEADROOM;
		pool[i].len = 0;
		pool[i].next = free_head;
		free_head = &pool[i];
		free_cnt++;
	}
}

struct PktBuf *pkt_alloc(void) {
	if (!free_head) {
		return NULL;
	}
	struct PktBuf *p = free_head;
	free_head = p->next;
	free_cnt--;
	p->in_use = 1;
	p->data = p->storage + PKT_HEADROOM;
	p->len = 0;
	p->next = NULL;
	return p;
}

struct PktBuf *pkt_clone(const struct PktBuf *src) {
	struct PktBuf *dst = pkt_alloc();
	if (!dst) {
		return NULL;
	}
	u_int head_off = (u_int)(src->data - src->storage);
	dst->data = dst->storage + head_off;
	dst->len = src->len;
	memcpy(dst->data, src->data, src->len);
	return dst;
}

void pkt_free(struct PktBuf *pkt) {
	if (!pkt || !pkt->in_use) {
		return;
	}
	pkt->in_use = 0;
	pkt->len = 0;
	pkt->next = free_head;
	free_head = pkt;
	free_cnt++;
}

u_char *pkt_push(struct PktBuf *pkt, u_int hdr_len) {
	if ((u_int)(pkt->data - pkt->storage) < hdr_len) {
		user_panic("pkt_push: headroom underflow (%u)", hdr_len);
	}
	pkt->data -= hdr_len;
	pkt->len += hdr_len;
	return pkt->data;
}

u_char *pkt_pull(struct PktBuf *pkt, u_int hdr_len) {
	if (pkt->len < hdr_len) {
		return NULL;
	}
	u_char *old = pkt->data;
	pkt->data += hdr_len;
	pkt->len -= hdr_len;
	return old;
}

u_char *pkt_put(struct PktBuf *pkt, u_int tail_len) {
	u_int used_end = (u_int)(pkt->data - pkt->storage) + pkt->len;
	if (used_end + tail_len > PKT_BUF_SIZE) {
		user_panic("pkt_put: tailroom overflow (%u)", tail_len);
	}
	u_char *pos = pkt->data + pkt->len;
	pkt->len += tail_len;
	return pos;
}

u_int pkt_free_count(void) {
	return free_cnt;
}
