/*
 * Minimal multi-core M-mode SBI firmware for QEMU virt (RV32).
 * Used automatically when system QEMU lacks opensbi-riscv32-generic-fw_dynamic.bin.
 * Implements:
 *   Legacy calls (a7):
 *     0: SBI_SET_TIMER (per-hart CLINT mtimecmp)
 *     1: SBI_CONSOLE_PUTCHAR
 *     2: SBI_CONSOLE_GETCHAR
 *     8: SBI_SHUTDOWN
 *   HSM extension (a7 = 0x48534D, a6 = 0):
 *     hart_start(hartid, start_addr, opaque)
 */

#define SBI_MAX_HARTS 8
#define SBI_EXT_HSM   0x48534D

.section .text.init, "ax"
.globl _sbi_start
_sbi_start:
    csrr t0, mhartid
    li t1, SBI_MAX_HARTS
    bgeu t0, t1, park

    # Set up per-hart 4 KiB M-mode trap stack in mscratch:
    # _sbi_stacks + (mhartid + 1) * 4096
    addi t1, t0, 1
    slli t1, t1, 12
    la t2, _sbi_stacks
    add t1, t2, t1
    csrw mscratch, t1

    # Set M-mode trap vector
    la t1, m_trap_vector
    csrw mtvec, t1

    # Initialize this hart's CLINT mtimecmp (0x02004000 + mhartid * 8) to infinity
    slli t1, t0, 3
    li t2, 0x02004000
    add t2, t2, t1
    li t1, -1
    sw t1, 0(t2)
    sw t1, 4(t2)

    # Delegate exceptions to S-mode (all except S-mode ecall bit 9 & M-mode ecall bit 11)
    li t1, 0xf5ff
    csrw medeleg, t1

    # Delegate S-mode interrupts (SSIP=1, STIP=5, SEIP=9)
    li t1, 0x222
    csrw mideleg, t1

    # Allow S-mode and U-mode to read cycle/time/instret
    li t1, 0xffffffff
    csrw mcounteren, t1

    # Configure PMP entry 0 (NAPOT) to allow S/U-mode full physical memory access
    li t1, 0xffffffff
    csrw pmpaddr0, t1
    li t1, 0x1f
    csrw pmpcfg0, t1

    # Set MPP = S-mode (01 << 11), MIE = 0
    li t1, (1 << 11)
    csrw mstatus, t1

    # Mark this hart as online/present
    slli t1, t0, 2
    la t2, sbi_hart_online
    add t2, t2, t1
    li t1, 1
    sw t1, 0(t2)
    fence rw, rw

    # Hart 0 boots the kernel immediately; secondary harts wait for SBI HSM hart_start
    bnez t0, secondary_wait

    # Determine kernel entry (check QEMU fw_dynamic_info in a2 if present, else 0x80200000)
    li t1, 0x80200000
    beqz a2, 1f
    lw t2, 0(a2)
    li t3, 0x4942534f
    bne t2, t3, 1f
    lw t1, 8(a2)
1:
    csrw mepc, t1
    mv a0, t0          # a0 = hartid (0)
    mret

secondary_wait:
    # Enable MSIE (bit 3) so wfi wakes immediately when Hart 0 writes CLINT MSIP
    li t1, (1 << 3)
    csrs mie, t1
    slli t1, t0, 2
    la t2, sbi_hart_start_addr
    add t2, t2, t1
2:
    lw t3, 0(t2)
    bnez t3, 3f
    wfi
    j 2b
3:
    # Clear pending MSIP for this hart and disable MSIE
    li t4, 0x02000000
    add t4, t4, t1
    sw zero, 0(t4)
    li t4, (1 << 3)
    csrc mie, t4
    fence rw, rw

    # Jump to start_addr in S-mode with a0 = hartid, a1 = opaque
    csrw mepc, t3
    mv a0, t0
    la t2, sbi_hart_opaque
    add t2, t2, t1
    lw a1, 0(t2)
    mret

park:
    wfi
    j park

.align 4
m_trap_vector:
    csrrw sp, mscratch, sp
    addi sp, sp, -48
    sw t0, 0(sp)
    sw t1, 4(sp)
    sw t2, 8(sp)
    sw t3, 12(sp)
    sw a0, 16(sp)
    sw a1, 20(sp)
    sw a2, 24(sp)
    sw a6, 28(sp)
    sw a7, 32(sp)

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
    li t0, SBI_EXT_HSM
    beq a7, t0, sbi_hsm

    li a0, -1
    sw a0, 16(sp)
    j trap_exit

sbi_set_timer:
    # Step 1: Compute this hart's CLINT mtimecmp address (0x02004000 + mhartid * 8),
    # and write the 64-bit stime_value (a0=lo, a1=hi) without spurious intermediate triggers
    # (write -1 to high word +4 first, then a0 to +0, then a1 to +4).
    # Exercise EL1.1: Your code here. (1/2)

    # Clear STIP (bit 5) and re-enable MTIE (bit 7)
    li t0, (1 << 5)
    csrc mip, t0
    li t0, (1 << 7)
    csrs mie, t0
    li a0, 0
    sw a0, 16(sp)
    j trap_exit

sbi_putchar:
    li t0, 0x10000000
    sb a0, 0(t0)
    li a0, 0
    sw a0, 16(sp)
    j trap_exit

sbi_getchar:
    li t0, 0x10000000
    lbu t1, 5(t0)
    andi t1, t1, 1
    beqz t1, sbi_getchar_none
    lbu a0, 0(t0)
    sw a0, 16(sp)
    j trap_exit
sbi_getchar_none:
    li a0, -1
    sw a0, 16(sp)
    j trap_exit

sbi_hsm:
    # Only FID 0 (hart_start) is implemented
    bnez a6, sbi_hsm_err
    # Validate target hartid (a0): < SBI_MAX_HARTS, online, not already started
    li t0, SBI_MAX_HARTS
    bgeu a0, t0, sbi_hsm_err
    csrr t0, mhartid
    beq a0, t0, sbi_hsm_err

    slli t1, a0, 2
    la t2, sbi_hart_online
    add t2, t2, t1
    lw t3, 0(t2)
    beqz t3, sbi_hsm_err

    la t2, sbi_hart_start_addr
    add t2, t2, t1
    lw t3, 0(t2)
    bnez t3, sbi_hsm_already

    # Step 2: Store opaque (a2) into sbi_hart_opaque[a0], execute 'fence rw, rw',
    # publish start_addr (a1) into sbi_hart_start_addr[a0] (pointed to by t2), execute
    # 'fence rw, rw', trigger target hart's CLINT MSIP (0x02000000 + a0 * 4 = 1),
    # and write return value a0 = 0, a1 = 0 to 16(sp) and 20(sp) before jumping to trap_exit.
    # Note: t1 already holds (a0 << 2) and t2 holds &sbi_hart_start_addr[a0].
    # Exercise EL1.1: Your code here. (2/2)
    j sbi_hsm_err

sbi_hsm_already:
    li a0, -6          # SBI_ERR_ALREADY_AVAILABLE
    sw a0, 16(sp)
    j trap_exit

sbi_hsm_err:
    li a0, -3          # SBI_ERR_INVALID_PARAM
    sw a0, 16(sp)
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
    lw t3, 12(sp)
    lw a0, 16(sp)
    lw a1, 20(sp)
    lw a2, 24(sp)
    lw a6, 28(sp)
    lw a7, 32(sp)
    addi sp, sp, 48
    csrrw sp, mscratch, sp
    mret

.section .data
.align 4
sbi_hart_online:
    .fill SBI_MAX_HARTS, 4, 0
sbi_hart_start_addr:
    .fill SBI_MAX_HARTS, 4, 0
sbi_hart_opaque:
    .fill SBI_MAX_HARTS, 4, 0
