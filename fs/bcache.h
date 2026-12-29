#ifndef _FS_BCACHE_H_
#define _FS_BCACHE_H_

#include <types.h>

// 512 x 4 KiB = 2 MiB LRU block cache mapped at [0x20000000, 0x20200000)
#define BCACHE_NBUF 512
#define BCACHE_BASE_VA 0x20000000UL

struct Buf {
	u_int blockno;
	u_int valid;
	u_int dirty;
	u_int refcnt;
	u_int lru_tick;
	u_char *data; // page-aligned PTE_LIBRARY page at BCACHE_BASE_VA + idx * BY2PG
};

void bcache_init(void);
struct Buf *bread(u_int blockno);
void bdirty(struct Buf *b);
void brelse(struct Buf *b);
void binvalidate(u_int blockno);
void bsync(void);

#endif
