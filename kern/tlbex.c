#include <env.h>
#include <pmap.h>

void passive_alloc(u_int va, Pde *pgdir, u_int asid) {
	struct Page *p = NULL;

	if (va < UTEMP) {
		panic("address too low: 0x%08x", va);
	}

	if (va >= USTACKTOP && va < UXSTACKTOP - BY2PG) {
		panic("invalid memory: 0x%08x", va);
	}

	if (va >= UENVS && va < UPAGES) {
		panic("envs zone: 0x%08x", va);
	}

	if (va >= UPAGES && va < UVPT) {
		panic("pages zone: 0x%08x", va);
	}

	if (va >= ULIM) {
		panic("kernel address: 0x%08x", va);
	}

	panic_on(page_alloc(&p));
	panic_on(page_insert(pgdir, asid, p, ROUNDDOWN(va, BY2PG), PTE_R | PTE_W | PTE_U | PTE_A | PTE_D));
}

#if !defined(LAB) || LAB >= 4
/* Overview:
 *   This is the TLB Mod exception handler in kernel.
 *   Our kernel allows user programs to handle TLB Mod exception in user mode, so we copy its
 *   context 'tf' into UXSTACK and modify the EPC to the registered user exception entry.
 *
 * Hints:
 *   'env_user_tlb_mod_entry' is the user space entry registered using
 *   'sys_set_user_tlb_mod_entry'.
 *
 *   The user entry should handle this TLB Mod exception and restore the context.
 */
void do_tlb_mod(struct Trapframe *tf) {
	struct Trapframe tmp_tf = *tf;

	if (tf->regs[2] < UXSTACKTOP - BY2PG || tf->regs[2] >= UXSTACKTOP) {
		tf->regs[2] = UXSTACKTOP;
	}
	tf->regs[2] -= sizeof(struct Trapframe);
	*(struct Trapframe *)tf->regs[2] = tmp_tf;
	if (curenv->env_user_tlb_mod_entry) {
		tf->regs[10] = tf->regs[2];
		tf->regs[2] -= sizeof(tf->regs[10]);
		tf->sscratch = tf->regs[2];
		// Hint: Set 'cp0_epc' in the context 'tf' to 'curenv->env_user_tlb_mod_entry'.
		/* Exercise 4.11: Your code here. */
		tf->sepc = curenv->env_user_tlb_mod_entry;
	} else {
		panic("TLB Mod but no user handler registered, with addr: %08X", tf->stval);
	}
}
#endif
