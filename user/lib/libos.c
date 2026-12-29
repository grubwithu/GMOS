#include <env.h>
#include <lib.h>
#include <mmu.h>

void exit_code(int code) {
#if !defined(LAB) || LAB >= 5
	close_all();
#endif
	syscall_env_exit(code);
	user_panic("unreachable code");
}

void exit(void) {
	exit_code(0);
}

volatile struct Env *env;
extern int main(int, char **);

void libmain(int argc, char **argv) {
	// set env to point at our env structure in envs[].
	env = &envs[ENVX(syscall_getenvid())];

	// call user main routine and propagate its return value as exit code
	int ret = main(argc, argv);

	exit_code(ret);
}
