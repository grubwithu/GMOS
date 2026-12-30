#ifndef _PLIC_H_
#define _PLIC_H_

#include <types.h>

#define PLIC_MAX_IRQS 32

void plic_init(void);
int plic_register_env(u_int irq, u_int envid);
void plic_unregister_env(u_int envid);
void plic_unmask_for_env(u_int irq);
int plic_consume_pending(u_int irq);
void plic_handle_irq(void);

#endif
