#include <cpu.h>
#include <env.h>
#include <error.h>
#include <mmu.h>
#include <plic.h>
#include <printk.h>
#include <spinlock.h>

/*
 * QEMU virt PLIC layout (mapped at VIR_PLIC_BEGIN = 0xAC000000 -> PA 0x0C000000):
 *   Hart 0 M-mode is context 0; Hart 0 S-mode is context 1.
 */
#define PLIC_S_CTX          1
#define PLIC_PRIORITY(irq)  (*(volatile uint32_t *)(VIR_PLIC_BEGIN + 4U * (irq)))
#define PLIC_ENABLE_S0      (*(volatile uint32_t *)(VIR_PLIC_BEGIN + 0x2000U + PLIC_S_CTX * 0x80U))
#define PLIC_THRESHOLD_S0   (*(volatile uint32_t *)(VIR_PLIC_BEGIN + 0x200000U + PLIC_S_CTX * 0x1000U))
#define PLIC_CLAIM_S0       (*(volatile uint32_t *)(VIR_PLIC_BEGIN + 0x200004U + PLIC_S_CTX * 0x1000U))

static u_int irq_owner[PLIC_MAX_IRQS];
static volatile u_int irq_pending[PLIC_MAX_IRQS];

void plic_init(void) {
	for (u_int i = 0; i < PLIC_MAX_IRQS; i++) {
		irq_owner[i] = 0;
		irq_pending[i] = 0;
	}
	PLIC_ENABLE_S0 = 0;
	PLIC_THRESHOLD_S0 = 0;
}

int plic_register_env(u_int irq, u_int envid) {
	if (irq == 0 || irq >= PLIC_MAX_IRQS) {
		return -E_INVAL;
	}
	spin_lock(&sched_lock);
	irq_owner[irq] = envid;
	irq_pending[irq] = 0;
	PLIC_PRIORITY(irq) = 1;
	PLIC_ENABLE_S0 |= (1U << irq);
	spin_unlock(&sched_lock);
	return 0;
}

void plic_unregister_env(u_int envid) {
	/* Caller holds sched_lock (or called during env_free) */
	for (u_int irq = 1; irq < PLIC_MAX_IRQS; irq++) {
		if (irq_owner[irq] == envid) {
			PLIC_ENABLE_S0 &= ~(1U << irq);
			irq_owner[irq] = 0;
			irq_pending[irq] = 0;
		}
	}
}

void plic_unmask_for_env(u_int irq) {
	if (irq > 0 && irq < PLIC_MAX_IRQS) {
		PLIC_ENABLE_S0 |= (1U << irq);
	}
}

int plic_consume_pending(u_int irq) {
	if (irq > 0 && irq < PLIC_MAX_IRQS && irq_pending[irq]) {
		irq_pending[irq] = 0;
		return 1;
	}
	return 0;
}

void plic_handle_irq(void) {
	for (;;) {
		u_int irq = PLIC_CLAIM_S0;
		if (irq == 0) {
			break;
		}
		if (irq < PLIC_MAX_IRQS) {
			/* Level-triggered VirtIO-MMIO storm protection & microkernel wakeup:
			 * Step 1: Clear (1U << irq) in PLIC_ENABLE_S0 BEFORE writing PLIC_CLAIM_S0 = irq,
			 *         so PLIC won't immediately re-interrupt before user-space net_serv ACKs
			 *         the device!
			 * Step 2: Under sched_lock, check irq_owner[irq]. If the owner env exists and is
			 *         blocked in IPC receive (ENV_NOT_RUNNABLE && env_ipc_recving), clear
			 *         irq_pending[irq] = 0, env_ipc_recving = 0, env_ipc_timeout = 0, set
			 *         return value e->env_tf.regs[10] = -E_INTR, mark ENV_RUNNABLE (env_cpu = -1),
			 *         and insert at HEAD of env_sched_list; otherwise set irq_pending[irq] = 1.
			 */
			/* Exercise EL5.1: Your code here. (1/2) */
			(void)irq_owner;
			(void)irq_pending;
			PLIC_CLAIM_S0 = irq;
		} else {
			PLIC_CLAIM_S0 = irq;
		}
	}
}
