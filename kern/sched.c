#include <cpu.h>
#include <env.h>
#include <pmap.h>
#include <printk.h>
#include <sched.h>
#include <spinlock.h>

extern Pde kpgdir[];

void schedule(int yield) {
	struct Cpu *cpu = this_cpu();

	spin_lock(&sched_lock);
	struct Env *e = cpu->cpu_env;
	cpu->sched_cnt--;

	if (yield == 0 && cpu->sched_cnt > 0 && e != NULL && e->env_status == ENV_RUNNABLE) {
		spin_unlock(&sched_lock);
		env_run(e);
	}

	if (e != NULL && e->env_status == ENV_RUNNABLE) {
		e->env_cpu = -1;
		TAILQ_INSERT_TAIL(&env_sched_list, e, env_sched_link);
	}
	cpu->cpu_env = NULL;

	if (TAILQ_EMPTY(&env_sched_list)) {
		cpu->cpu_pgdir = kpgdir;
		pgdir_refresh();
		spin_unlock(&sched_lock);
		cpu_idle_enter(cpu->kstack_top);
	}

	e = TAILQ_FIRST(&env_sched_list);
	TAILQ_REMOVE(&env_sched_list, e, env_sched_link);
	e->env_cpu = (int)cpu->hartid;
	cpu->cpu_env = e;
	cpu->sched_cnt = e->env_pri;
	spin_unlock(&sched_lock);

	env_run(e);
}
