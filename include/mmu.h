#ifndef _MMU_H_
#define _MMU_H_

#include <error.h>

#define BY2PG 4096		// bytes to a page
#define PDMAP (4 * 1024 * 1024) // bytes mapped by a page directory entry
#define PGSHIFT 12
#define PDSHIFT 22 // log2(PDMAP)
#define PDX(va) ((((u_long)(va)) >> 22) & 0x03FF)
#define PTX(va) ((((u_long)(va)) >> 12) & 0x03FF)
#define PTE_ADDR(pte) (((u_long)(pte) & ~0x3FF) << 2)

// Page number field of an address
#define PPN(va) (((u_long)(va)) >> 12)
#define VPN(va) (((u_long)(va)) >> 12)

/* Page Table/Directory Entry flags */

// Valid bit. If 0 any address matching this entry will cause a tlb miss exception (TLBL/TLBS).
#define PTE_V (0x01UL)

// Read bit. 1 to allow read.
#define PTE_R (0x01UL << 1)

// Write bit. 1 to allow writes.
#define PTE_W (0x01UL << 2)

// Executable bit.
#define PTE_X (0x01UL << 3)

// User mode bit. If 1 this entry can be used in user mode when mapping.
#define PTE_U (0x01UL << 4)

// Global bit. When the G bit in a TLB entry is set, that TLB entry will match solely on the VPN
// field, regardless of whether the TLB entry’s ASID field matches the value in EntryHi.
#define PTE_G (0x01UL << 5)

// Accessed bit. If 1 this entry has been read or written.
#define PTE_A (0x01UL << 6)

// Dirty bit, If 1 this entry has been changed by virtual address.
#define PTE_D (0x01UL << 7)

// Copy On Write. Reserved for software, used by fork.
// This bit use 'RSW'
#define PTE_COW (0x01UL << 8)

// Shared memmory. Reserved for software, used by fork.
#define PTE_LIBRARY (0x01UL << 9)


#define PHY_MEM_BEGIN 0x80000000UL
#define PHY_MEM_KERNEL_BEGIN 0x80200000UL
#define PHY_MEM_KERNEL_END 0x80600000UL
#define PHY_MEM_END 0x84000000UL

// device
#define PHY_VIRIO_BEGIN 0x10001000UL
#define VIR_VIRIO_BEGIN 0xA0001000UL
#define PHY_VIRIO_END 0x10009000UL
#define VIR_VIRIO_END 0xA0009000UL

// QEMU virt PLIC (4 MiB region mapped via Sv32 superpage at 0xAC000000)
#define PHY_PLIC_BEGIN 0x0C000000UL
#define VIR_PLIC_BEGIN 0xAC000000UL


/*
 o     4G ----------->  +----------------------------+------------0x100000000
 o                      |       ...                  |  kseg2
 o      KSEG2    -----> +----------------------------+------------0xc000 0000
 o                      |          Devices           |  kseg1
 o      KSEG1    -----> +----------------------------+------------0xa000 0000
 o                      |      Invalid Memory        |   /|\
 o                      +----------------------------+----|-------Physical Memory Max
 o                      |       ...                  |  kseg0
 o      KSTACKTOP-----> +----------------------------+----|-------0x8040 0000-------end
 o                      |       Kernel Stack         |    | KSTKSIZE            /|\
 o                      +----------------------------+----|------                |
 o                      |       Kernel Text          |    |                    PDMAP
 o      KERNBASE -----> +----------------------------+----|-------0x8001 0000    |
 o                      |      Exception Entry       |   \|/                    \|/
 o      ULIM     -----> +----------------------------+------------0x8000 0000-------
 o                      |         User VPT           |     PDMAP                /|\
 o      UVPT     -----> +----------------------------+------------0x7fc0 0000    |
 o                      |           pages            |     PDMAP                 |
 o      UPAGES   -----> +----------------------------+------------0x7f80 0000    |
 o                      |           envs             |     PDMAP                 |
 o  UTOP,UENVS   -----> +----------------------------+------------0x7f40 0000    |
 o  UXSTACKTOP -/       |     user exception stack   |     BY2PG                 |
 o                      +----------------------------+------------0x7f3f f000    |
 o                      |                            |     BY2PG                 |
 o      USTACKTOP ----> +----------------------------+------------0x7f3f e000    |
 o                      |     normal user stack      |     BY2PG                 |
 o                      +----------------------------+------------0x7f3f d000    |
 a                      |                            |                           |
 a                      ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~                           |
 a                      .                            .                           |
 a                      .                            .                         kuseg
 a                      .                            .                           |
 a                      |~~~~~~~~~~~~~~~~~~~~~~~~~~~~|                           |
 a                      |                            |                           |
 o       UTEXT   -----> +----------------------------+------------0x0040 0000    |
 o                      |      reserved for COW      |     BY2PG                 |
 o       UCOW    -----> +----------------------------+------------0x003f f000    |
 o                      |   reversed for temporary   |     BY2PG                 |
 o       UTEMP   -----> +----------------------------+------------0x003f e000    |
 o                      |       invalid memory       |                          \|/
 a     0 ------------>  +----------------------------+ ----------------------------
 o
*/

#define KERNBASE 0x80010000

#define KSTACKTOP (ULIM + PDMAP)
#define ULIM 0x80000000

#define UVPT (ULIM - PDMAP)
#define UPAGES (UVPT - PDMAP)
#define UENVS (UPAGES - PDMAP)

#define UTOP UENVS
#define UXSTACKTOP UTOP

#define USTACKTOP (UTOP - 2 * BY2PG)
#define UTEXT PDMAP
#define UCOW (UTEXT - BY2PG)
#define UTEMP (UCOW - BY2PG)

#ifndef __ASSEMBLER__

/*
 * Part 3.  Our helper functions.
 */
#include <string.h>
#include <types.h>

extern u_long npage;

typedef u_long Pde;
typedef u_long Pte;

/**
 * 由于 RISC-V 在未开启 MMU 时全部是直接映射，
 * 所以不存在 kva 和 pa 的地址转换，
 * 同一个物理地址的 kva 和 pa 一定是完全相同的。
 * 并且在建立内存映射机制时，应该对内核所在的 0x80200000 ~ 0x80600000 映射到相应的虚拟地址上。
*/
#define PADDR(kva)                                                                                 \
	({                                                                                         \
		(u_int) kva;                                                                  \
	})

#define KADDR(pa)                                                                                  \
	({                                                                                         \
		(u_int) pa;                                                                  \
	})

#define assert(x)                                                                                  \
	do {                                                                                       \
		if (!(x)) {                                                                        \
			panic("assertion failed: %s", #x);                                         \
		}                                                                                  \
	} while (0)

#define TRUP(_p)                                                                                   \
	({                                                                                         \
		typeof((_p)) __m_p = (_p);                                                         \
		(u_int) __m_p > ULIM ? (typeof(_p))ULIM : __m_p;                                   \
	})

extern void tlb_out(u_int asid, u_int va);
#endif //!__ASSEMBLER__
#endif // !_MMU_H_
