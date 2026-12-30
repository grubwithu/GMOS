#include <cpu.h>
#include <env.h>
#include <mmu.h>
#include <plic.h>
#include <pmap.h>
#include <printk.h>
#include <sched.h>
#include <spinlock.h>
#include <syscall.h>
#include <trap.h>

extern Pde kpgdir[];

/* Overview:
 * 	This function is used to print a character on screen.
 *
 * Pre-Condition:
 * 	`c` is the character you want to print.
 */
void sys_putchar(int c) {
	spin_lock(&console_lock);
	printcharc((char)c);
	spin_unlock(&console_lock);
	return;
}

/* Overview:
 * 	This function is used to print a string of bytes on screen.
 *
 * Pre-Condition:
 * 	`s` is base address of the string, and `num` is length of the string.
 */
int sys_print_cons(const void *s, u_int num) {
	if (((u_int)s + num) > UTOP || ((u_int)s) >= UTOP || (s > s + num)) {
		return -E_INVAL;
	}
	spin_lock(&console_lock);
	u_int i;
	for (i = 0; i < num; i++) {
		printcharc(((char *)s)[i]);
	}
	spin_unlock(&console_lock);
	return 0;
}

/* Overview:
 *	This function provides the environment id of current process.
 *
 * Post-Condition:
 * 	return the current environment id
 */
u_int sys_getenvid(void) {
	return curenv->env_id;
}

/* Overview:
 *   Give up remaining CPU time slice for 'curenv'.
 *
 * Post-Condition:
 *   Another env is scheduled.
 *
 * Hint:
 *   This function will never return.
 */
// void sys_yield(void);
void __attribute__((noreturn)) sys_yield(void) {
	// Hint: Just use 'schedule' with 'yield' set.
	/* Exercise 4.7: Your code here. */
	if (curenv) {
		curenv->env_tf = *this_cpu()->tf_temp;
		curenv->env_tf.regs[10] = 0;
	}
	schedule(1);
}

/* Overview:
 * 	This function is used to destroy the current environment.
 *
 * Pre-Condition:
 * 	The parameter `envid` must be the environment id of a
 * process, which is either a child of the caller of this function
 * or the caller itself.
 *
 * Post-Condition:
 *  Returns 0 on success.
 *  Returns the original error if underlying calls fail.
 */
int sys_env_destroy(u_int envid) {
	struct Env *e;
	try(envid2env(envid, &e, 1));

	printk("[%08x] destroying %08x\n", curenv->env_id, e->env_id);
	env_destroy(e);
	return 0;
}

/* Overview:
 *   Register the entry of user space TLB Mod handler of 'envid'.
 *
 * Post-Condition:
 *   The 'envid''s TLB Mod exception handler entry will be set to 'func'.
 *   Returns 0 on success.
 *   Returns the original error if underlying calls fail.
 */
int sys_set_tlb_mod_entry(u_int envid, u_int func) {
	struct Env *env;

	/* Step 1: Convert the envid to its corresponding 'struct Env *' using 'envid2env'. */
	/* Exercise 4.12: Your code here. (1/2) */
	try(envid2env(envid, &env, 1));
	/* Step 2: Set its 'env_user_tlb_mod_entry' to 'func'. */
	/* Exercise 4.12: Your code here. (2/2) */
	env->env_user_tlb_mod_entry = func;
	return 0;
}

/* Overview:
 *   Check 'va' is illegal or not, according to include/mmu.h
 */
static inline int is_illegal_va(u_long va) {
	return va < UTEMP || va >= UTOP;
}

static inline int is_illegal_va_range(u_long va, u_int len) {
	if (len == 0) {
		return 0;
	}
	return va + len < va || va < UTEMP || va + len > UTOP;
}

/* Overview:
 *   Allocate a physical page and map 'va' to it with 'perm' in the address space of 'envid'.
 *   If 'va' is already mapped, that original page is sliently unmapped.
 *   'envid2env' should be used with 'checkperm' set, like in most syscalls, to ensure the target is
 * either the caller or its child.
 *
 * Post-Condition:
 *   Return 0 on success.
 *   Return -E_BAD_ENV: 'checkperm' of 'envid2env' fails for 'envid'.
 *   Return -E_INVAL:   'va' is illegal (should be checked using 'is_illegal_va').
 *   Return the original error: underlying calls fail (you can use 'try' macro).
 *
 * Hint:
 *   You may want to use the following functions:
 *   'envid2env', 'page_alloc', 'page_insert', 'try' (macro)
 */
int sys_mem_alloc(u_int envid, u_int va, u_int perm) {
	struct Env *env;
	struct Page *pp;

	/* Step 1: Check if 'va' is a legal user virtual address using 'is_illegal_va'. */
	/* Exercise 4.4: Your code here. (1/3) */
	if (is_illegal_va(va)) {
		return -E_INVAL;
	}
	/* Step 2: Convert the envid to its corresponding 'struct Env *' using 'envid2env'. */
	/* Hint: **Always** validate the permission in syscalls! */
	/* Exercise 4.4: Your code here. (2/3) */
	try(envid2env(envid, &env, 1));
	/* Step 3: Allocate a physical page using 'page_alloc'. */
	/* Exercise 4.4: Your code here. (3/3) */
	try(page_alloc(&pp));
	/* Step 4: Map the allocated page at 'va' with permission 'perm' using 'page_insert'. */
	return page_insert(env->env_pgdir, env->env_asid, pp, va, perm);
}

/* Overview:
 *   Find the physical page mapped at 'srcva' in the address space of env 'srcid', and map 'dstid''s
 *   'dstva' to it with 'perm'.
 *
 * Post-Condition:
 *   Return 0 on success.
 *   Return -E_BAD_ENV: 'checkperm' of 'envid2env' fails for 'srcid' or 'dstid'.
 *   Return -E_INVAL: 'srcva' or 'dstva' is illegal, or 'srcva' is unmapped in 'srcid'.
 *   Return the original error: underlying calls fail.
 *
 * Hint:
 *   You may want to use the following functions:
 *   'envid2env', 'page_lookup', 'page_insert'
 */
int sys_mem_map(u_int srcid, u_int srcva, u_int dstid, u_int dstva, u_int perm) {
	struct Env *srcenv;
	struct Env *dstenv;
	struct Page *pp;

	/* Step 1: Check if 'srcva' and 'dstva' are legal user virtual addresses using
	 * 'is_illegal_va'. */
	/* Exercise 4.5: Your code here. (1/4) */
	if (is_illegal_va(srcva) || is_illegal_va(dstva)) {
		return -E_INVAL;
	}

	/* Step 2: Convert the 'srcid' to its corresponding 'struct Env *' using 'envid2env'. */
	/* Exercise 4.5: Your code here. (2/4) */
	try(envid2env(srcid, &srcenv, 1));
	/* Step 3: Convert the 'dstid' to its corresponding 'struct Env *' using 'envid2env'. */
	/* Exercise 4.5: Your code here. (3/4) */
	try(envid2env(dstid, &dstenv, 1));
	/* Step 4: Find the physical page mapped at 'srcva' in the address space of 'srcid'. */
	/* Return -E_INVAL if 'srcva' is not mapped. */
	/* Exercise 4.5: Your code here. (4/4) */
	Pte* pte;
	pp = page_lookup(srcenv->env_pgdir, srcva, &pte);
	if (!pp) {
		return -E_INVAL;
	}
	/* Step 5: Map the physical page at 'dstva' in the address space of 'dstid'. */
	return page_insert(dstenv->env_pgdir, dstenv->env_asid, pp, dstva, perm);
}

/* Overview:
 *   Unmap the physical page mapped at 'va' in the address space of 'envid'.
 *   If no physical page is mapped there, this function silently succeeds.
 *
 * Post-Condition:
 *   Return 0 on success.
 *   Return -E_BAD_ENV: 'checkperm' of 'envid2env' fails for 'envid'.
 *   Return -E_INVAL:   'va' is illegal.
 *   Return the original error when underlying calls fail.
 */
int sys_mem_unmap(u_int envid, u_int va) {
	struct Env *e;

	/* Step 1: Check if 'va' is a legal user virtual address using 'is_illegal_va'. */
	/* Exercise 4.6: Your code here. (1/2) */
	if (is_illegal_va(va)) {
		return -E_INVAL;
	}
	/* Step 2: Convert the envid to its corresponding 'struct Env *' using 'envid2env'. */
	/* Exercise 4.6: Your code here. (2/2) */
	try(envid2env(envid, &e, 1));
	/* Step 3: Unmap the physical page at 'va' in the address space of 'envid'. */
	page_remove(e->env_pgdir, e->env_asid, va);
	return 0;
}

/* Overview:
 *   Allocate a new env as a child of 'curenv'.
 *
 * Post-Condition:
 *   Returns the child's envid on success, and
 *   - The new env's 'env_tf' is copied from the kernel stack, except for $v0 set to 0 to indicate
 *     the return value in child.
 *   - The new env's 'env_status' is set to 'ENV_NOT_RUNNABLE'.
 *   - The new env's 'env_pri' is copied from 'curenv'.
 *   Returns the original error if underlying calls fail.
 *
 * Hint:
 *   This syscall works as an essential step in user-space 'fork' and 'spawn'.
 */
int sys_exofork(void) {
	struct Env *e;

	/* Step 1: Allocate a new env using 'env_alloc'. */
	/* Exercise 4.9: Your code here. (1/4) */
	try(env_alloc(&e, curenv->env_id));

	/* Step 2: Copy the current Trapframe below 'KSTACKTOP' to the new env's 'env_tf'. */
	/* Exercise 4.9: Your code here. (2/4) */
	e->env_tf = *this_cpu()->tf_temp;

	/* Step 3: Set the new env's 'env_tf.regs[2]' to 0 to indicate the return value in child. */
	/* Exercise 4.9: Your code here. (3/4) */
	e->env_tf.regs[10] = 0;

	/* Step 4: Set up the new env's 'env_status' and 'env_pri'.  */
	/* Exercise 4.9: Your code here. (4/4) */
	e->env_status = ENV_NOT_RUNNABLE;
	e->env_pri = curenv->env_pri;

	return e->env_id;
}

/* Overview:
 *   Set 'envid''s 'env_status' to 'status' and update 'env_sched_list'.
 *
 * Post-Condition:
 *   Returns 0 on success.
 *   Returns -E_INVAL if 'status' is neither 'ENV_RUNNABLE' nor 'ENV_NOT_RUNNABLE'.
 *   Returns the original error if underlying calls fail.
 *
 * Hint:
 *   The invariant that 'env_sched_list' contains and only contains all runnable envs should be
 *   maintained.
 */
int sys_set_env_status(u_int envid, u_int status) {
	struct Env *env;

	/* Step 1: Check if 'status' is valid. */
	/* Exercise 4.14: Your code here. (1/3) */
	if (status != ENV_RUNNABLE && status != ENV_NOT_RUNNABLE) {
		return -E_INVAL;
	}
	//printk("Env %X\n", env->env_id);
	spin_lock(&sched_lock);
	/* Step 2: Convert the envid to its corresponding 'struct Env *' using 'envid2env'. */
	int r = envid2env(envid, &env, 1);
	if (r < 0) {
		spin_unlock(&sched_lock);
		return r;
	}

	/* Step 3: Update 'env_sched_list' if the 'env_status' of 'env' is being changed. */
	if (env->env_status != status) {
		if (env->env_status == ENV_RUNNABLE && env->env_cpu == -1) {
			TAILQ_REMOVE(&env_sched_list, env, env_sched_link);
		} else if (status == ENV_RUNNABLE && env->env_cpu == -1) {
			TAILQ_INSERT_TAIL(&env_sched_list, env, env_sched_link);
		}
	}

	/* Step 4: Set the 'env_status' of 'env'. */
	env->env_status = status;
	spin_unlock(&sched_lock);
	return 0;
}

/* Overview:
 *  Set envid's trap frame to 'tf'.
 *
 * Post-Condition:
 *  The target env's context is set to 'tf'.
 *  Returns 0 on success (except when the 'envid' is the current env, so no value could be
 * returned).
 *  Returns -E_INVAL if the environment cannot be manipulated or 'tf' is invalid.
 *  Returns the original error if other underlying calls fail.
 */
int sys_set_trapframe(u_int envid, struct Trapframe *tf) {
	if (is_illegal_va_range((u_long)tf, sizeof *tf)) {
		return -E_INVAL;
	}
	struct Env *env;
	try(envid2env(envid, &env, 1));
	if (env == curenv) {
		*this_cpu()->tf_temp = *tf;
		// return `tf->regs[10]` (a0) instead of 0, because return value overrides regs[10]
		// on current trapframe.
		return tf->regs[10];
	} else {
		env->env_tf = *tf;
		return 0;
	}
}

/* Overview:
 * 	Kernel panic with message `msg`.
 *
 * Post-Condition:
 * 	This function will halt the system.
 */
void sys_panic(char *msg) {
	panic("%s", TRUP(msg));
}

/* Overview:
 *   Wait for a message (a value, together with a page if 'dstva' is not 0) from other envs.
 *   'curenv' is blocked until a message is sent.
 *
 * Post-Condition:
 *   Return 0 on success.
 *   Return -E_INVAL: 'dstva' is neither 0 nor a legal address.
 */
int sys_ipc_recv(u_int dstva) {
	/* Step 1: Check if 'dstva' is either zero or a legal address. */
	if (dstva != 0 && is_illegal_va(dstva)) {
		return -E_INVAL;
	}

	/* Step 2: Save curenv's Trapframe (*this_cpu()->tf_temp, with regs[10] = 0) BEFORE
	 *         publishing env_ipc_recving = 1 under sched_lock, so no other hart can wake
	 *         and run curenv before its context is saved.
	 * Step 3: Under sched_lock, set env_ipc_dstva, env_ipc_recving = 1,
	 *         env_status = ENV_NOT_RUNNABLE, env_cpu = -1, detach this_cpu()->cpu_env = NULL,
	 *         switch cpu_pgdir to kpgdir + pgdir_refresh(), unlock, and call schedule(1).
	 */
	/* Exercise EL1.6: Your code here. (2/3) */
	panic("Exercise EL1.6 (2/3) not implemented");
	return 0;
}

int sys_ipc_try_send(u_int envid, u_int value, u_int srcva, u_int perm) {
	struct Env *e;
	struct Page *p;

	/* Step 1: Check if 'srcva' is either zero or a legal address. */
	if (is_illegal_va(srcva) && srcva != 0) {
		return -E_INVAL;
	}

	/* Step 2: Under sched_lock, look up target env 'e' via envid2env(envid, &e, 0) and
	 *         verify e->env_ipc_recving != 0 (else return -E_IPC_NOT_RECV).
	 * Step 3: If srcva != 0, look up the page in curenv->env_pgdir and page_insert() it
	 *         into e->env_pgdir at e->env_ipc_dstva BEFORE marking 'e' runnable!
	 *         (Note lock order: sched_lock -> pmap_lock inside page_lookup/page_insert.)
	 * Step 4: Fill env_ipc_value, env_ipc_from, env_ipc_perm (PTE_V | perm), clear
	 *         env_ipc_recving = 0, set env_status = ENV_RUNNABLE, env_cpu = -1, insert
	 *         'e' at the tail of env_sched_list, release sched_lock, and return 0.
	 */
	/* Exercise EL1.6: Your code here. (3/3) */
	(void)e;
	(void)p;
	(void)value;
	(void)perm;
	(void)envid;
	return -E_IPC_NOT_RECV;
}

int sys_cgetc(void) {
	spin_lock(&console_lock);
	int ch = scancharc();
	spin_unlock(&console_lock);
	return ch < 0 ? 0 : ch;
}

/* Overview:
 *  This function is used to write data at 'va' with length 'len' to a device physical address
 *  'pa'. Remember to check the validity of 'va' and 'pa' (see Hint below);
 *
 *  'va' is the starting address of source data, 'len' is the
 *  length of data (in bytes), 'pa' is the physical address of
 *  the device (maybe with a offset).
 *
 * Post-Condition:
 *  Data within [va, va+len) is copied to the physical address 'pa'.
 *  Return 0 on success.
 *  Return -E_INVAL on bad address.
 *
 * Hint: Use the unmapped and uncached segment in kernel address space (KSEG1) to perform MMIO.
 * Hint: You can use 'is_illegal_va_range' to validate 'va'.
 * Hint: You MUST use 'memcpy' to copy data after checking the validity.
 *
 *  All valid device and their physical address ranges:
 *	* ---------------------------------*
 *	|   device   | start addr | length |
 *	* -----------+------------+--------*
 *	|  console   | 0x10000000 | 0x20   | (dev_cons.h)
 *	|  IDE disk  | 0x13000000 | 0x4200 | (dev_disk.h)
 *	|    rtc     | 0x15000000 | 0x200  | (dev_rtc.h)
 *	* ---------------------------------*
 */
int sys_write_dev(u_int va, u_int pa, u_int len) {
	/* Exercise 5.1: Your code here. (1/2) */
	if (is_illegal_va_range(va, len)) {
		return -E_INVAL;
	}
	if (!(pa >= VIR_VIRIO_BEGIN && pa + len < VIR_VIRIO_END)) {
		return -E_INVAL;
	}
	memcpy(pa, va, len);
	return 0;
}

/* Overview:
 *  This function is used to read data from a device physical address.
 *  Remember to check the validity of addresses (same as in 'sys_write_dev').
 *
 * Post-Condition:
 *  Data at 'pa' is copied from device to [va, va+len).
 *  Return 0 on success.
 *  Return -E_INVAL on bad address.
 *
 * Hint: You MUST use 'memcpy' to copy data after checking the validity.
 */
int sys_read_dev(u_int va, u_int pa, u_int len) {
	/* Exercise 5.1: Your code here. (2/2) */
	if (is_illegal_va_range(va, len)) {
		return -E_INVAL;
	}
	if (!(pa >= VIR_VIRIO_BEGIN && pa + len < VIR_VIRIO_END)) {
		return -E_INVAL;
	}
	memcpy(va, pa, len);
	return 0;
}

int sys_get_page_table_entry(u_int va, u_int* pte) {
	Pte *_pte;
	spin_lock(&pmap_lock);
	Pde *_pde = ((void *)cur_pgdir) + (PDX(va) << 2);
	if ((*_pde) & PTE_V) {
		_pte = (void *)(((*_pde) << 2) & ~0xFFF) + (PTX(va) << 2);
		if ((*_pte) & PTE_V) {
			u_int val = *_pte;
			spin_unlock(&pmap_lock);
			*pte = val;
			return 0;
		}
	}
	spin_unlock(&pmap_lock);
	return -E_INVAL;
}

int sys_get_page_directory_entry(u_int va) {
	spin_lock(&pmap_lock);
	u_int val = *(u_int *)(((void *)cur_pgdir) + (PDX(va) << 2));
	spin_unlock(&pmap_lock);
	return val;
}

void __attribute__((noreturn)) sys_env_exit(int code) {
	/* Record 'code' into curenv->env_exit_code, print "[%08x] destroying %08x\n",
	 * and destroy curenv via env_destroy(curenv). */
	/* Exercise EL2.1: Your code here. (1/3) */
	(void)code;
	panic("Exercise EL2.1 (1/3) not implemented");
}

int sys_get_exit_code(u_int envid, int *out_code) {
	if (out_code != NULL && is_illegal_va_range((u_long)out_code, sizeof(int))) {
		return -E_INVAL;
	}
	int code = 0;
	int r = env_get_exit_code(envid, &code);
	if (r < 0) {
		return r;
	}
	if (out_code != NULL) {
		*out_code = code;
	}
	return 0;
}

int sys_chdir(const char *path) {
	/* Step 1: Validate that 'path' is non-NULL and every byte up to '\0' (at most
	 *         sizeof(curenv->env_cwd) - 1 chars) resides at a legal user VA (is_illegal_va).
	 * Step 2: Require non-empty absolute path starting with '/' that fits in curenv->env_cwd,
	 *         then copy it (including '\0') into curenv->env_cwd and return 0.
	 */
	/* Exercise EL2.1: Your code here. (2/3) */
	(void)path;
	return -E_INVAL;
}

/*
 * Additional syscalls for extended labs (EL02 ~ EL05) are registered below.
 */

int sys_irq_register(u_int irq) {
	int r = plic_register_env(irq, curenv->env_id);
	if (r == 0) {
		curenv->env_irq = irq;
	}
	return r;
}

int sys_ipc_recv_timeout(u_int dstva, u_int timeout_ticks) {
	if (dstva != 0 && is_illegal_va(dstva)) {
		return -E_INVAL;
	}

	/* Event-driven microkernel wait for IPC message, bound PLIC IRQ, or timer expiry:
	 * Step 1: If curenv->env_irq != 0, under sched_lock call plic_unmask_for_env(e->env_irq)
	 *         and if plic_consume_pending(e->env_irq) != 0, unlock and return -E_INTR!
	 * Step 2: Save e->env_tf = *this_cpu()->tf_temp (with regs[10] = 0) BEFORE acquiring
	 *         sched_lock to sleep.
	 * Step 3: Under sched_lock, re-check plic_consume_pending(e->env_irq) (return -E_INTR if
	 *         an IRQ arrived), else set env_ipc_dstva = dstva, env_ipc_recving = 1,
	 *         env_ipc_timeout = timeout_ticks, env_status = ENV_NOT_RUNNABLE, env_cpu = -1,
	 *         detach cpu_env = NULL, switch to kpgdir + pgdir_refresh(), unlock, and schedule(1).
	 */
	/* Exercise EL5.1: Your code here. (2/2) */
	(void)timeout_ticks;
	panic("Exercise EL5.1 (2/2) not implemented");
	return -E_INVAL;
}

void ipc_tick_timeouts(void) {
	spin_lock(&sched_lock);
	for (int i = 0; i < NENV; i++) {
		struct Env *e = &envs[i];
		if (e->env_status == ENV_NOT_RUNNABLE && e->env_ipc_recving &&
		    e->env_ipc_timeout > 0) {
			e->env_ipc_timeout--;
			if (e->env_ipc_timeout == 0) {
				e->env_ipc_recving = 0;
				e->env_tf.regs[10] = (unsigned long)(-E_TIMEOUT);
				e->env_status = ENV_RUNNABLE;
				e->env_cpu = -1;
				TAILQ_INSERT_TAIL(&env_sched_list, e, env_sched_link);
			}
		}
	}
	spin_unlock(&sched_lock);
}

void *syscall_table[MAX_SYSNO] = {
    [SYS_putchar] = sys_putchar,
    [SYS_print_cons] = sys_print_cons,
    [SYS_getenvid] = sys_getenvid,
    [SYS_yield] = sys_yield,
    [SYS_env_destroy] = sys_env_destroy,
    [SYS_set_tlb_mod_entry] = sys_set_tlb_mod_entry,
    [SYS_mem_alloc] = sys_mem_alloc,
    [SYS_mem_map] = sys_mem_map,
    [SYS_mem_unmap] = sys_mem_unmap,
    [SYS_exofork] = sys_exofork,
    [SYS_set_env_status] = sys_set_env_status,
    [SYS_set_trapframe] = sys_set_trapframe,
    [SYS_panic] = sys_panic,
    [SYS_ipc_try_send] = sys_ipc_try_send,
    [SYS_ipc_recv] = sys_ipc_recv,
    [SYS_cgetc] = sys_cgetc,
    [SYS_write_dev] = sys_write_dev,
    [SYS_read_dev] = sys_read_dev,
	[SYS_get_page_table_entry] = sys_get_page_table_entry,
	[SYS_get_page_directory_entry] = sys_get_page_directory_entry,
	[SYS_env_exit] = sys_env_exit,
	[SYS_get_exit_code] = sys_get_exit_code,
	[SYS_chdir] = sys_chdir,
	[SYS_irq_register] = sys_irq_register,
	[SYS_ipc_recv_timeout] = sys_ipc_recv_timeout,
};

/* Overview:
 *   Call the function in 'syscall_table' indexed at 'sysno' with arguments from user context and
 * stack.
 *
 * Hint:
 *   Use sysno from $a0 to dispatch the syscall.
 *   The possible arguments are stored at $a1, $a2, $a3, [$sp + 16 bytes], [$sp + 20 bytes] in
 *   order.
 *   Number of arguments cannot exceed 5.
 */
void do_syscall(struct Trapframe *tf) {
	int (*func)(u_int, u_int, u_int, u_int, u_int);
	int sysno = tf->regs[10];
	if (sysno < 0 || sysno >= MAX_SYSNO) {
		tf->regs[10] = -E_NO_SYS;
		return;
	}

	/* Step 1: Add the EPC in 'tf' by a word (size of an instruction). */
	/* Exercise 4.2: Your code here. (1/4) */
	tf->sepc += sizeof(unsigned long);

	/* Step 2: Use 'sysno' to get 'func' from 'syscall_table'. */
	/* Exercise 4.2: Your code here. (2/4) */
	func = syscall_table[sysno];
	/* Step 3: First 3 args are stored in $a1, $a2, $a3. */
	u_int arg1 = tf->regs[11];
	u_int arg2 = tf->regs[12];
	u_int arg3 = tf->regs[13];
	u_int arg4 = tf->regs[14];
	u_int arg5 = tf->regs[15];
	/* Exercise 4.2: Your code here. (3/4) */
	// arg4 = *(u_int*)(((void*)tf->regs[2]) + 16);
	// arg5 = *(u_int*)(((void*)tf->regs[2]) + 20);

	/**
	 * 保存当前核的 Trapframe 指针，供 sys_yield / sys_exofork / sys_ipc_recv / sys_set_trapframe 使用。
	*/
	this_cpu()->tf_temp = tf;

	/* Step 5: Invoke 'func' with retrieved arguments and store its return value to $v0 in 'tf'.
	 */
	/* Exercise 4.2: Your code here. (4/4) */

	tf->regs[10] = func(arg1, arg2, arg3, arg4, arg5);

}
