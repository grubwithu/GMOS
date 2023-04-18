#include <asm/asm.h>
#include <mmu.h>

.data
KERNEL_STACK:
	.space 0x8000


.section .text.start_mos
EXPORT(_start)
# .set at
# .set reorder
	/* disable interrupts */
	la	sp, KERNEL_STACK
	li	t0, 0x08000
	add	sp, sp, t0
	ori	t1, t1, 0x1
	csrrw	t1, stvec, t1
	csrr	t0, sstatus
	li	t1, 0x40000 // Set SUM of sstatus
	or	t0, t0, t1
	csrrw	t0, sstatus, t0

	/* hint: you can reference the memory layout in include/mmu.h */
	/* set up the kernel stack */
	/* Exercise 1.3: Your code here. (1/2) */
	/* jump to mips_init */
	/* Exercise 1.3: Your code here. (2/2) */
	li	a0, 65
	jal	printcharc
	jal scancharc
	j	mips_init
