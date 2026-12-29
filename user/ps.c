#include <lib.h>

static const char *status_name(u_int st, int cpu) {
	if (st == ENV_RUNNABLE) {
		return (cpu >= 0) ? "RUNNING " : "RUNNABLE";
	}
	if (st == ENV_NOT_RUNNABLE) {
		return "BLOCKED ";
	}
	return "FREE    ";
}

int main(void) {
	printf("   ENVID    PARENT  CPU    STATUS      RUNS  CWD\n");
	int total = 0;
	for (int i = 0; i < NENV; i++) {
		u_int st = envs[i].env_status;
		if (st == ENV_FREE) {
			continue;
		}
		int cpu = envs[i].env_cpu;
		char cwd[MAXPATHLEN];
		if (envs[i].env_cwd[0]) {
			strcpy(cwd, (const char *)envs[i].env_cwd);
		} else {
			strcpy(cwd, "/");
		}
		if (cpu >= 0) {
			printf("%08x  %08x   %2d    %s  %6u  %s\n",
			       envs[i].env_id, envs[i].env_parent_id, cpu,
			       status_name(st, cpu), envs[i].env_runs, cwd);
		} else {
			printf("%08x  %08x    -    %s  %6u  %s\n",
			       envs[i].env_id, envs[i].env_parent_id,
			       status_name(st, cpu), envs[i].env_runs, cwd);
		}
		total++;
	}
	printf("Total active environments: %d\n", total);
	return 0;
}
