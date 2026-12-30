#include <asm/csrdef.h>
#include <cpu.h>
#include <drivers/dev_sbi.h>
#include <printk.h>
#include <stddef.h>

_Static_assert(sizeof(struct Cpu) == 32, "struct Cpu size must match start.S shift (1 << 5)");
_Static_assert(offsetof(struct Cpu, hartid) == CPU_HARTID, "CPU_HARTID offset mismatch");
_Static_assert(offsetof(struct Cpu, kstack_top) == CPU_KSTACK_TOP, "CPU_KSTACK_TOP offset mismatch");

struct Cpu cpus[NCPU];
u_char kstacks[NCPU][KSTACK_SIZE] __attribute__((aligned(KSTACK_SIZE)));
volatile u_int ncpu_online = 1;

static inline __attribute__((unused)) u_int r_sstatus(void) {
	u_int x;
	asm volatile("csrr %0, sstatus" : "=r"(x));
	return x;
}

void push_off(void) {
	/* Step 1: Read current sstatus (via r_sstatus()) and clear SSTATUS_SIE to disable
	 *         local interrupts on this hart.
	 * Step 2: If this_cpu()->ncli == 0, save whether SSTATUS_SIE was previously enabled
	 *         into this_cpu()->intena.
	 * Step 3: Increment this_cpu()->ncli.
	 */
	/* Exercise EL1.4: Your code here. (1/4) */
}

void pop_off(void) {
	/* Step 1: Check this_cpu()->ncli >= 1 (panic on underflow), then decrement ncli.
	 * Step 2: Only when ncli reaches 0 AND intena != 0, re-enable SSTATUS_SIE.
	 */
	/* Exercise EL1.4: Your code here. (2/4) */
}

void smp_start_secondary_harts(void) {
	u_int boot_hart = cpuid();
	u_int expected = 1;

	for (u_int h = 0; h < NCPU; h++) {
		if (h == boot_hart) {
			continue;
		}
		long r = SBI_HART_START(h, (u_long)_start_secondary, h);
		if (r == 0) {
			expected++;
		}
	}

	// Wait briefly until all started secondary harts finish MMU & trap setup
	while (ncpu_online < expected) {
		asm volatile("nop");
	}
	printk("SMP: %u hart(s) online.\n", ncpu_online);
}
