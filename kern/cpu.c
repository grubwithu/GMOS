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

static inline u_int r_sstatus(void) {
	u_int x;
	asm volatile("csrr %0, sstatus" : "=r"(x));
	return x;
}

void push_off(void) {
	u_int old = r_sstatus();
	asm volatile("csrrc x0, sstatus, %0" : : "r"(SSTATUS_SIE));
	struct Cpu *c = this_cpu();
	if (c->ncli == 0) {
		c->intena = (old & SSTATUS_SIE) ? 1 : 0;
	}
	c->ncli++;
}

void pop_off(void) {
	struct Cpu *c = this_cpu();
	if (c->ncli < 1) {
		panic("pop_off: ncli underflow on hart %u", c->hartid);
	}
	c->ncli--;
	if (c->ncli == 0 && c->intena) {
		asm volatile("csrrs x0, sstatus, %0" : : "r"(SSTATUS_SIE));
	}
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
