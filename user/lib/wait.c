#include <env.h>
#include <lib.h>

int waitpid(u_int envid, int *status) {
	const volatile struct Env *e;

	e = &envs[ENVX(envid)];
	while (e->env_id == envid && e->env_status != ENV_FREE) {
		syscall_yield();
	}
	int code = 0;
	int r = syscall_get_exit_code(envid, &code);
	if (status != NULL) {
		*status = (r == 0) ? code : -1;
	}
	return r;
}

void wait(u_int envid) {
	waitpid(envid, NULL);
}
