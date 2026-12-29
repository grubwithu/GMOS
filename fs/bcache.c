#include "bcache.h"
#include "serv.h"

static struct Buf bufs[BCACHE_NBUF];
static u_int global_tick = 1;

void bcache_init(void) {
	global_tick = 1;
	for (int i = 0; i < BCACHE_NBUF; i++) {
		bufs[i].blockno = 0;
		bufs[i].valid = 0;
		bufs[i].dirty = 0;
		bufs[i].refcnt = 0;
		bufs[i].lru_tick = 0;
		bufs[i].data = NULL;
	}
}

static void bwrite_buf(struct Buf *b) {
	if (!b->valid || !b->dirty || b->data == NULL) {
		return;
	}
	ide_write(0, b->blockno * SECT2BLK, b->data, SECT2BLK);
	b->dirty = 0;
}

static void ensure_buf_page(int idx) {
	if (bufs[idx].data == NULL) {
		void *va = (void *)(BCACHE_BASE_VA + (u_long)idx * BY2PG);
		int r = syscall_mem_alloc(0, va, PTE_U | PTE_R | PTE_W | PTE_D | PTE_LIBRARY);
		if (r < 0) {
			user_panic("bcache: syscall_mem_alloc failed: %d", r);
		}
		bufs[idx].data = (u_char *)va;
	}
}

struct Buf *bread(u_int blockno) {
	// 1. Check cache hit
	for (int i = 0; i < BCACHE_NBUF; i++) {
		if (bufs[i].valid && bufs[i].blockno == blockno) {
			bufs[i].refcnt++;
			bufs[i].lru_tick = ++global_tick;
			return &bufs[i];
		}
	}

	// 2. Find an unused slot first, or evict LRU unpinned slot
	int victim = -1;
	for (int i = 0; i < BCACHE_NBUF; i++) {
		if (!bufs[i].valid) {
			victim = i;
			break;
		}
	}

	if (victim < 0) {
		u_int best_tick = 0xFFFFFFFFU;
		for (int i = 0; i < BCACHE_NBUF; i++) {
			// Do not evict buffers pinned by fs_serv (refcnt > 0) or
			// currently mapped into a client process via FSREQ_MAP (pageref > 1).
			if (bufs[i].refcnt > 0) {
				continue;
			}
			if (bufs[i].data != NULL && pageref(bufs[i].data) > 1) {
				continue;
			}
			if (bufs[i].lru_tick < best_tick) {
				best_tick = bufs[i].lru_tick;
				victim = i;
			}
		}
	}

	if (victim < 0) {
		user_panic("bcache: all %d buffers are pinned!", BCACHE_NBUF);
	}

	struct Buf *b = &bufs[victim];
	if (b->valid && b->dirty) {
		bwrite_buf(b);
	}

	ensure_buf_page(victim);
	ide_read(0, blockno * SECT2BLK, b->data, SECT2BLK);
	b->blockno = blockno;
	b->valid = 1;
	b->dirty = 0;
	b->refcnt = 1;
	b->lru_tick = ++global_tick;
	return b;
}

void bdirty(struct Buf *b) {
	if (b && b->valid) {
		b->dirty = 1;
	}
}

void brelse(struct Buf *b) {
	if (!b) {
		return;
	}
	if (b->refcnt == 0) {
		user_panic("brelse: refcnt underflow on block %u", b->blockno);
	}
	b->refcnt--;
	b->lru_tick = ++global_tick;
}

void binvalidate(u_int blockno) {
	for (int i = 0; i < BCACHE_NBUF; i++) {
		if (bufs[i].valid && bufs[i].blockno == blockno) {
			bufs[i].dirty = 0;
			if (bufs[i].refcnt == 0 &&
			    (bufs[i].data == NULL || pageref(bufs[i].data) <= 1)) {
				bufs[i].valid = 0;
			}
			return;
		}
	}
}

void bsync(void) {
	for (int i = 0; i < BCACHE_NBUF; i++) {
		if (bufs[i].valid && bufs[i].dirty) {
			bwrite_buf(&bufs[i]);
		}
	}
}
