#include <asm/asm.h>
#include <cpu.h>
#include <mmu.h>

.section .boot, "ax"
EXPORT(_start)
	# a0 = hartid passed by SBI
	slli	t0, a0, 5
	la	t1, cpus
	add	tp, t1, t0
	sw	a0, CPU_HARTID(tp)

	addi	t0, a0, 1
	slli	t0, t0, 14
	la	t1, kstacks
	add	t1, t1, t0
	sw	tp, -4(t1)
	addi	sp, t1, -16
	sw	sp, CPU_KSTACK_TOP(tp)
	csrw	sscratch, zero

	j	riscv_init

EXPORT(_start_secondary)
	# a0 = hartid passed by SBI HSM hart_start
	# Step 1: Set tp = &cpus[a0] (sizeof(struct Cpu) == 32 == 1 << 5) and record CPU_HARTID(tp).
	# Step 2: Compute this hart's 16 KiB kernel stack top: kstacks + (a0 + 1) * KSTACK_SIZE,
	#         save tp at -4(stack_top) for SAVE_ALL recovery, set sp = stack_top - 16,
	#         record CPU_KSTACK_TOP(tp), clear sscratch = 0, and jump to riscv_secondary_init.
	# Hint: Refer to _start above.
	# Exercise EL1.2: Your code here.
1:
	wfi
	j	1b
