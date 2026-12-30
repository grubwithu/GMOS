#include <lib.h>
#include <mmu.h>

#define UHEAP_BEGIN 0x10000000UL
#define UHEAP_MAX   0x20000000UL
#define HDR_MAGIC   0x474D4F53UL // "GMOS"
#define ALIGN16(x)  (((x) + 15UL) & ~15UL)

struct BlockHdr {
	size_t size; // payload size in bytes (multiple of 16)
	u_int free;
	u_int magic;
	struct BlockHdr *prev;
	struct BlockHdr *next;
} __attribute__((aligned(16)));

#define HDR_SIZE sizeof(struct BlockHdr)

static struct BlockHdr *heap_head = NULL;
static struct BlockHdr *heap_tail = NULL;
static u_long heap_brk = UHEAP_BEGIN;

static struct BlockHdr *heap_grow(size_t min_payload) {
	size_t total = ALIGN16(min_payload) + HDR_SIZE;
	size_t alloc_bytes = ROUND(total, BY2PG);

	if (heap_brk + alloc_bytes > UHEAP_MAX) {
		return NULL;
	}

	u_long base = heap_brk;
	for (u_long off = 0; off < alloc_bytes; off += BY2PG) {
		if (syscall_mem_alloc(0, (void *)(base + off), PTE_U | PTE_R | PTE_W | PTE_D) < 0) {
			for (u_long undo = 0; undo < off; undo += BY2PG) {
				syscall_mem_unmap(0, (void *)(base + undo));
			}
			return NULL;
		}
	}
	heap_brk += alloc_bytes;

	struct BlockHdr *blk = (struct BlockHdr *)base;
	blk->size = alloc_bytes - HDR_SIZE;
	blk->free = 1;
	blk->magic = HDR_MAGIC;
	blk->prev = heap_tail;
	blk->next = NULL;

	if (heap_tail) {
		heap_tail->next = blk;
		// Coalesce if previous tail was also free and contiguous
		if (heap_tail->free &&
		    (u_long)heap_tail + HDR_SIZE + heap_tail->size == (u_long)blk) {
			heap_tail->size += HDR_SIZE + blk->size;
			heap_tail->next = NULL;
			return heap_tail;
		}
	} else {
		heap_head = blk;
	}
	heap_tail = blk;
	return blk;
}

static void split_block(struct BlockHdr *blk, size_t need) {
	if (blk->size >= need + HDR_SIZE + 16) {
		struct BlockHdr *rem = (struct BlockHdr *)((u_char *)blk + HDR_SIZE + need);
		rem->size = blk->size - need - HDR_SIZE;
		rem->free = 1;
		rem->magic = HDR_MAGIC;
		rem->prev = blk;
		rem->next = blk->next;
		if (blk->next) {
			blk->next->prev = rem;
		} else {
			heap_tail = rem;
		}
		blk->next = rem;
		blk->size = need;
	}
}

void *malloc(size_t size) {
	/* Step 1: Normalize size == 0 to 16 and round up to 16-byte alignment via ALIGN16(size).
	 * Step 2: Traverse heap_head using First-Fit (assert b->magic == HDR_MAGIC); if a free
	 *         block has b->size >= need, split_block(b, need), mark b->free = 0, and return
	 *         payload pointer ((u_char *)b + HDR_SIZE).
	 * Step 3: If no existing block fits, grow the heap via heap_grow(need), split_block,
	 *         mark b->free = 0, and return its payload pointer (or NULL on OOM).
	 */
	/* Exercise EL2.2: Your code here. (1/2) */
	(void)size;
	(void)heap_head;
	(void)heap_grow;
	(void)split_block;
	return NULL;
}

void free(void *ptr) {
	/* Step 1: Ignore ptr == NULL. Compute header b = (struct BlockHdr *)((u_char *)ptr - HDR_SIZE),
	 *         validate bounds [UHEAP_BEGIN, heap_brk), b->magic == HDR_MAGIC, and !b->free.
	 * Step 2: Mark b->free = 1.
	 * Step 3: Coalesce forward with b->next if b->next is free and virtually contiguous
	 *         ((u_long)b + HDR_SIZE + b->size == (u_long)b->next), updating heap_tail if needed.
	 * Step 4: Coalesce backward with b->prev if b->prev is free and virtually contiguous.
	 */
	/* Exercise EL2.2: Your code here. (2/2) */
	(void)ptr;
}

void *calloc(size_t nmemb, size_t size) {
	if (nmemb != 0 && size > (~(size_t)0) / nmemb) {
		return NULL;
	}
	size_t total = nmemb * size;
	void *p = malloc(total);
	if (p) {
		memset(p, 0, total);
	}
	return p;
}

void *realloc(void *ptr, size_t size) {
	if (ptr == NULL) {
		return malloc(size);
	}
	if (size == 0) {
		free(ptr);
		return NULL;
	}
	struct BlockHdr *b = (struct BlockHdr *)((u_char *)ptr - HDR_SIZE);
	if (b->magic != HDR_MAGIC) {
		user_panic("realloc: invalid pointer %08x", (u_int)ptr);
	}
	size_t need = ALIGN16(size);
	if (b->size >= need) {
		split_block(b, need);
		return ptr;
	}
	void *np = malloc(size);
	if (!np) {
		return NULL;
	}
	memcpy(np, ptr, b->size);
	free(ptr);
	return np;
}
