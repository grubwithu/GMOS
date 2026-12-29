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
			/*
			 * VirtIO-MMIO interrupts are level-triggered: mask this IRQ at PLIC
			 * before completing so it does not re-trigger before user-space net_serv
			 * acknowledges VIRTIO_MMIO_INTERRUPT_ACK. It is unmasked when net_serv
			 * re-enters sys_ipc_recv_timeout.
			 */
			PLIC_ENABLE_S0 &= ~(1U << irq);
			PLIC_CLAIM_S0 = irq;

			spin_lock(&sched_lock);
			u_int owner_id = irq_owner[irq];
			struct Env *e = NULL;
			if (owner_id != 0 && envid2env(owner_id, &e, 0) == 0 &&
			    e->env_status == ENV_NOT_RUNNABLE && e->env_ipc_recving) {
				irq_pending[irq] = 0;
				e->env_ipc_recving = 0;
				e->env_ipc_timeout = 0;
				e->env_tf.regs[10] = (unsigned long)(-E_INTR);
				e->env_status = ENV_RUNNABLE;
				e->env_cpu = -1;
				TAILQ_INSERT_HEAD(&env_sched_list, e, env_sched_link);
			} else {
				irq_pending[irq] = 1;
			}
			spin_unlock(&sched_lock);
		} else {
			PLIC_CLAIM_S0 = irq;
		}
	}
}
