#include <lib.h>

static int run_and_wait(char *prog, char **argv, int expected_rc) {
	int pid = spawn(prog, argv);
	if (pid < 0) {
		printf("testcc: failed to spawn '%s': %d\n", prog, pid);
		return -1;
	}
	int st = -1;
	waitpid(pid, &st);
	if (st != expected_rc) {
		printf("testcc: '%s' exited with %d (expected %d)\n", prog, st, expected_rc);
		return -1;
	}
	return 0;
}

int main(void) {
	debugf("testcc: compiling and running /examples/{hello,fib,primes,ptr}.c...\n");

	char *cc_hello[] = {"cc", "-v", "/examples/hello.c", "-o", "/cc_hello", NULL};
	user_assert(run_and_wait("cc", cc_hello, 0) == 0);
	char *run_hello[] = {"/cc_hello", "argA", "argB", NULL};
	user_assert(run_and_wait("/cc_hello", run_hello, 0) == 0);

	char *cc_fib[] = {"cc", "-v", "/examples/fib.c", "-o", "/cc_fib", NULL};
	user_assert(run_and_wait("cc", cc_fib, 0) == 0);
	char *run_fib[] = {"/cc_fib", NULL};
	user_assert(run_and_wait("/cc_fib", run_fib, 0) == 0);

	char *cc_primes[] = {"cc", "-v", "/examples/primes.c", "-o", "/cc_primes", NULL};
	user_assert(run_and_wait("cc", cc_primes, 0) == 0);
	char *run_primes[] = {"/cc_primes", NULL};
	user_assert(run_and_wait("/cc_primes", run_primes, 0) == 0);

	char *cc_ptr[] = {"cc", "-v", "/examples/ptr.c", "-o", "/cc_ptr", NULL};
	user_assert(run_and_wait("cc", cc_ptr, 0) == 0);
	char *run_ptr[] = {"/cc_ptr", NULL};
	user_assert(run_and_wait("/cc_ptr", run_ptr, 0) == 0);

	remove("/cc_hello");
	remove("/cc_fib");
	remove("/cc_primes");
	remove("/cc_ptr");

	debugf("testcc passed!\n");
	return 0;
}
