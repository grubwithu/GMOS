#include <asm/asm.h>
#include <mmu.h>


.section .boot
EXPORT(_start)
# .set at
# .set reorder
	# Set sp register
	li	sp, 0x805FF000

	# Disable mmu
	li	t0, SATP_MODE_SV32
	csrrc	zero, satp, t0

	j	riscv_init
