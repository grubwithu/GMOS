#ifndef _PMAP_H_
#define _PMAP_H_

#include <cpu.h>
#include <mmu.h>
#include <printk.h>
#include <queue.h>
#include <types.h>

#define cur_pgdir (this_cpu()->cpu_pgdir)

extern struct Page *pages;

LIST_HEAD(Page_list, Page);
typedef LIST_ENTRY(Page) Page_LIST_entry_t;

struct Page {
	Page_LIST_entry_t pp_link; /* free list link */

	// Ref is the count of pointers (usually in page table entries)
	// to this page.  This only holds for pages allocated using
	// page_alloc.  Pages allocated at boot time using pmap.c's "alloc"
	// do not have valid reference count fields.

	u_short pp_ref;
};

extern struct Page_list page_free_list;

static inline u_long page2ppn(struct Page *pp) {
	return pp - pages;
}

static inline u_long page2pa(struct Page *pp) {
	return (page2ppn(pp) << PGSHIFT) | 0x80000000UL;
}

static inline struct Page *pa2page(u_long pa) {
	pa &= (~0x80000000UL);
	if (PPN(pa) >= npage) {
		panic("pa2page called with invalid pa: %x", pa);
	}
	return &pages[PPN(pa)];
}

/**
 * 现在这个函数和 page2pa 没有任何区别
*/
static inline u_long page2kva(struct Page *pp) {
	return KADDR(page2pa(pp));
}

static inline u_long va2pa(Pde *pgdir, u_long va) {
	Pte *p;

	pgdir = &pgdir[PDX(va)];
	if (!(*pgdir & PTE_V)) {
		return ~0;
	}
	p = (Pte *)KADDR(PTE_ADDR(*pgdir));
	if (!(p[PTX(va)] & PTE_V)) {
		return ~0;
	}
	return PTE_ADDR(p[PTX(va)]);
}

void riscv_detect_memory(void);
void riscv_vm_init(void);
void page_init(void);
void *alloc(u_int n, u_int align, int clear);

int page_alloc(struct Page **pp);
void page_free(struct Page *pp);
void page_decref(struct Page *pp);
void pgdir_refresh(void);
int page_insert(Pde *pgdir, u_int asid, struct Page *pp, u_long va, u_int perm);
struct Page *page_lookup(Pde *pgdir, u_long va, Pte **ppte);
void page_remove(Pde *pgdir, u_int asid, u_long va);
void tlb_invalidate(u_int asid, u_long va);
void passive_alloc(u_int va, Pde *pgdir, u_int asid);
void do_tlb_mod(struct Trapframe *tf);

extern struct Page *pages;

void physical_memory_manage_check(void);
void page_check(void);

void riscv_mmu_test();
void riscv_mmu_enable(void);
void riscv_mmu_enable_secondary(void);
void va_walk(Pde* pgdir, u_int va);

#endif /* _PMAP_H_ */
