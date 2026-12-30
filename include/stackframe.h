#include <asm/asm.h>
#include <asm/csrdef.h>
#include <cpu.h>
#include <mmu.h>
#include <trap.h>

#define TF_SIZE ((32 + 10) * 4)

// clang-format off
.macro SAVE_ALL
	# Step 1: Swap sp with sscratch.
	# - If trapped from U-mode: sscratch holds this_cpu->kstack_top (non-zero), so sp becomes
	#   the kernel stack and sscratch saves user sp.
	# - If trapped from S-mode (e.g. wfi idle): sscratch is 0, so swap back to keep kernel sp.
	# Exercise EL1.3: Your code here. (1/4)

	addi	sp, sp, -TF_SIZE
	sw      x0, TF_REG0(sp)
	sw      x1, TF_REG1(sp)
	sw      x3, TF_REG3(sp)
	sw      x4, TF_REG4(sp)
	sw      x5, TF_REG5(sp)
	sw      x6, TF_REG6(sp)
	sw      x7, TF_REG7(sp)
	sw      x8, TF_REG8(sp)
	sw      x9, TF_REG9(sp)
	sw      x10, TF_REG10(sp)
	sw      x11, TF_REG11(sp)
	sw      x12, TF_REG12(sp)
	sw      x13, TF_REG13(sp)
	sw      x14, TF_REG14(sp)
	sw      x15, TF_REG15(sp)
	sw      x16, TF_REG16(sp)
	sw      x17, TF_REG17(sp)
	sw      x18, TF_REG18(sp)
	sw      x19, TF_REG19(sp)
	sw      x20, TF_REG20(sp)
	sw      x21, TF_REG21(sp)
	sw      x22, TF_REG22(sp)
	sw      x23, TF_REG23(sp)
	sw      x24, TF_REG24(sp)
	sw      x25, TF_REG25(sp)
	sw      x26, TF_REG26(sp)
	sw      x27, TF_REG27(sp)
	sw      x28, TF_REG28(sp)
	sw      x29, TF_REG29(sp)
	sw      x30, TF_REG30(sp)
	sw      x31, TF_REG31(sp)

	# Save original sp (from sscratch if trapped from U-mode, else sp + TF_SIZE)
	csrr	t0, sscratch
	bnez	t0, 2f
	addi	t0, sp, TF_SIZE
2:
	sw		t0, TF_REG2(sp)
	sw		t0, TF_SSCRATCH(sp)

	# Step 2: Clear sscratch to 0 (marking CPU is now in S-mode), and recover this hart's
	# kernel tp from *(struct Cpu **)((sp & ~(KSTACK_SIZE - 1)) + KSTACK_SIZE - 4).
	# Exercise EL1.3: Your code here. (2/4)

	csrr	t0, sstatus
	sw		t0, TF_SSTATUS(sp)

	csrr	t0, sie
	sw		t0, TF_SIE(sp)

	csrr	t0, stvec
	sw		t0, TF_STVEC(sp)

	csrr	t0, scounteren
	sw		t0, TF_SCOUNTEREN(sp)

	csrr	t0, sepc
	sw		t0, TF_SEPC(sp)

	csrr	t0, scause
	sw		t0, TF_SCAUSE(sp)

	csrr	t0, stval
	sw		t0, TF_STVAL(sp)

	csrr	t0, sip
	sw		t0, TF_SIP(sp)

	csrr	t0, satp
	sw		t0, TF_SATP(sp)
.endm

/*
 * Restore user context from Trapframe pointed to by sp, arm sscratch with
 * this_cpu->kstack_top, clear SPP to return to U-mode, and restore user sp last.
 */
.macro RESTORE_SOME
	lw		t0, TF_SSTATUS(sp)
	csrw	sstatus, t0
	lw		t0, TF_SEPC(sp)
	csrw	sepc, t0

	# Step 3: Arm sscratch with this hart's kernel stack top (CPU_KSTACK_TOP(tp))
	# for the next U-mode trap.
	# Exercise EL1.3: Your code here. (3/4)

	# Clear SPP so sret returns to U-mode
	li		t0, SSTATUS_SPP
	csrrc	x0, sstatus, t0

	lw      x31, TF_REG31(sp)
	lw      x30, TF_REG30(sp)
	lw		x29, TF_REG29(sp)
	lw      x28, TF_REG28(sp)
	lw      x27, TF_REG27(sp)
	lw      x26, TF_REG26(sp)
	lw      x25, TF_REG25(sp)
	lw      x24, TF_REG24(sp)
	lw      x23, TF_REG23(sp)
	lw      x22, TF_REG22(sp)
	lw      x21, TF_REG21(sp)
	lw      x20, TF_REG20(sp)
	lw      x19, TF_REG19(sp)
	lw      x18, TF_REG18(sp)
	lw      x17, TF_REG17(sp)
	lw      x16, TF_REG16(sp)
	lw      x15, TF_REG15(sp)
	lw      x14, TF_REG14(sp)
	lw      x13, TF_REG13(sp)
	lw      x12, TF_REG12(sp)
	lw      x11, TF_REG11(sp)
	lw      x10, TF_REG10(sp)
	lw      x9, TF_REG9(sp)
	lw      x8, TF_REG8(sp)
	lw      x7, TF_REG7(sp)
	lw      x6, TF_REG6(sp)
	lw      x5, TF_REG5(sp)
	lw      x4, TF_REG4(sp)
	lw      x3, TF_REG3(sp)
	lw      x1, TF_REG1(sp)
	lw      x2, TF_REG2(sp)
.endm
