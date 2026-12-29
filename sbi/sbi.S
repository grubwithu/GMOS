/*
 * Minimal M-mode legacy SBI firmware for QEMU virt (RV32).
 * Used automatically when system QEMU lacks opensbi-riscv32-generic-fw_dynamic.bin.
 * Implements the 4 legacy SBI calls used by GMOS:
 *   0: SBI_SET_TIMER
 *   1: SBI_CONSOLE_PUTCHAR
 *   2: SBI_CONSOLE_GETCHAR
 *   8: SBI_SHUTDOWN
 */

.section .text.init, "ax"
.globl _sbi_start
_sbi_start:
    # Only hart 0 boots; park secondary harts
    csrr t0, mhartid
    bnez t0, park

    # Set up M-mode trap stack in mscratch
    la t0, _sbi_stack_top
    csrw mscratch, t0

    # Set M-mode trap vector
    la t0, m_trap_vector
    csrw mtvec, t0

    # Initialize CLINT mtimecmp (hart 0) to infinity
    li t0, 0x02004000
    li t1, -1
    sw t1, 0(t0)
    sw t1, 4(t0)

    # Delegate exceptions to S-mode (all except S-mode ecall bit 9 & M-mode ecall bit 11)
    li t0, 0xf5ff
    csrw medeleg, t0

    # Delegate S-mode interrupts (SSIP=1, STIP=5, SEIP=9)
    li t0, 0x222
    csrw mideleg, t0

    # Allow S-mode and U-mode to read cycle/time/instret
    li t0, 0xffffffff
    csrw mcounteren, t0

    # Configure PMP entry 0 (NAPOT) to allow S/U-mode full physical memory access
    li t0, 0xffffffff
    csrw pmpaddr0, t0
    li t0, 0x1f
    csrw pmpcfg0, t0

    # Set MPP = S-mode (01 << 11)
    li t0, (1 << 11)
    csrw mstatus, t0

    # Jump to kernel entry (check QEMU fw_dynamic_info in a2 if present, else 0x80200000)
    li t0, 0x80200000
    beqz a2, 1f
    lw t1, 0(a2)
    li t2, 0x4942534f
    bne t1, t2, 1f
    lw t0, 8(a2)
1:
    csrw mepc, t0
    mret

park:
    wfi
    j park

.align 4
m_trap_vector:
    csrrw sp, mscratch, sp
    addi sp, sp, -32
    sw t0, 0(sp)
    sw t1, 4(sp)
    sw t2, 8(sp)
    sw a0, 12(sp)
    sw a1, 16(sp)
    sw a7, 20(sp)

    csrr t0, mcause
    # Machine timer interrupt (0x80000007)
    li t1, 0x80000007
    beq t0, t1, handle_mtimer

    # Environment call from S-mode (9)
    li t1, 9
    beq t0, t1, handle_sbi_ecall

    # Unhandled M-mode trap: power off
    j do_shutdown

handle_mtimer:
    # Disable MTIE (bit 7) and inject STIP (bit 5) into S-mode
    li t0, (1 << 7)
    csrc mie, t0
    li t0, (1 << 5)
    csrs mip, t0
    j trap_exit

handle_sbi_ecall:
    csrr t0, mepc
    addi t0, t0, 4
    csrw mepc, t0

    beqz a7, sbi_set_timer
    li t0, 1
    beq a7, t0, sbi_putchar
    li t0, 2
    beq a7, t0, sbi_getchar
    li t0, 8
    beq a7, t0, do_shutdown

    li a0, -1
    sw a0, 12(sp)
    j trap_exit

sbi_set_timer:
    # Write 64-bit stime_value (a0=lo, a1=hi) to CLINT mtimecmp (0x02004000)
    li t0, 0x02004000
    li t1, -1
    sw t1, 4(t0)
    sw a0, 0(t0)
    sw a1, 4(t0)
    # Clear STIP (bit 5) and re-enable MTIE (bit 7)
    li t0, (1 << 5)
    csrc mip, t0
    li t0, (1 << 7)
    csrs mie, t0
    li a0, 0
    sw a0, 12(sp)
    j trap_exit

sbi_putchar:
    li t0, 0x10000000
    sb a0, 0(t0)
    li a0, 0
    sw a0, 12(sp)
    j trap_exit

sbi_getchar:
    li t0, 0x10000000
    lbu t1, 5(t0)
    andi t1, t1, 1
    beqz t1, sbi_getchar_none
    lbu a0, 0(t0)
    sw a0, 12(sp)
    j trap_exit
sbi_getchar_none:
    li a0, -1
    sw a0, 12(sp)
    j trap_exit

do_shutdown:
    # QEMU virt sifive_test finisher
    li t0, 0x00100000
    li t1, 0x5555
    sw t1, 0(t0)
1:  wfi
    j 1b

trap_exit:
    lw t0, 0(sp)
    lw t1, 4(sp)
    lw t2, 8(sp)
    lw a0, 12(sp)
    lw a1, 16(sp)
    lw a7, 20(sp)
    addi sp, sp, 32
    csrrw sp, mscratch, sp
    mret
