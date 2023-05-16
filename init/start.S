#include <asm/asm.h>
#include <mmu.h>


.section .boot
EXPORT(_start)
# .set at
# .set reorder
	# Set sp register
	li	sp, 0x805FF000

	j	riscv_init
