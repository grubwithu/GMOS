#include <cpu.h>
#include <env.h>
#include <pmap.h>
#include <printk.h>
#include <sched.h>
#include <spinlock.h>

extern Pde kpgdir[];

void schedule(int yield) {
	/* Multi-core Round-Robin Scheduler (invariant under sched_lock:
	 *   e in env_sched_list <==> e->env_status == ENV_RUNNABLE && e->env_cpu == -1)
	 *
	 * Step 1: Acquire sched_lock, get e = cpu->cpu_env, and decrement cpu->sched_cnt.
	 * Step 2: If !yield && cpu->sched_cnt > 0 && e != NULL && e->env_status == ENV_RUNNABLE,
	 *         unlock sched_lock and keep running 'e' via env_run(e).
	 * Step 3: Otherwise, if e != NULL && e->env_status == ENV_RUNNABLE, set e->env_cpu = -1
	 *         and push 'e' back to the tail of env_sched_list. Clear cpu->cpu_env = NULL.
	 * Step 4: If env_sched_list is empty, switch cpu->cpu_pgdir = kpgdir, pgdir_refresh(),
	 *         release sched_lock, and enter idle loop via cpu_idle_enter(cpu->kstack_top).
	 * Step 5: Pop the head 'e' of env_sched_list, set e->env_cpu = cpu->hartid,
	 *         cpu->cpu_env = e, cpu->sched_cnt = e->env_pri, unlock sched_lock, and env_run(e).
	 */
	/* Exercise EL1.7: Your code here. */
	(void)yield;
	(void)kpgdir;
	panic("Exercise EL1.7 not implemented");
}
