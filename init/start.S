#include <asm/asm.h>
#include <mmu.h>


.section .boot
EXPORT(_start)
# .set at
# .set reorder
	/* disable interrupts */
	li	sp, 0x80600000
	# ori	t1, t1, 0x1
	# csrrw	t1, stvec, t1
	# csrr	t0, sstatus
	# li	t1, 0x40000 // Set SUM of sstatus
	# or	t0, t0, t1
	# csrrw	t0, sstatus, t0

	/* hint: you can reference the memory layout in include/mmu.h */
	/* set up the kernel stack */
	/* Exercise 1.3: Your code here. (1/2) */
	/* jump to mips_init */
	/* Exercise 1.3: Your code here. (2/2) */
	j	mips_init
