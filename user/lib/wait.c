#include <env.h>
#include <lib.h>

int waitpid(u_int envid, int *status) {
	/* Step 1: Look up &envs[ENVX(envid)] and yield while e->env_id == envid &&
	 *         e->env_status != ENV_FREE.
	 * Step 2: Query exit code via syscall_get_exit_code(envid, &code); if 'status' is
	 *         non-NULL, store code (or -1 on lookup failure) into *status, and return r.
	 */
	/* Exercise EL2.1: Your code here. (3/3) */
	(void)envid;
	(void)status;
	return -E_BAD_ENV;
}

void wait(u_int envid) {
	waitpid(envid, NULL);
}
