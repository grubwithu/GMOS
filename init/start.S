#include <asm/asm.h>
#include <mmu.h>


.section .boot, "ax"
EXPORT(_start)
	# Set sp register
	li	sp, 0x805FF000

	j	riscv_init
