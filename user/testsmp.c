#include <lib.h>

#define NWORKERS 4
#define WORK_ITERS 200000
#define SHARED_VA ((volatile struct SmpStats *)0x50000000)

struct SmpStats {
	volatile u_int done[NWORKERS];
	volatile u_int checksum[NWORKERS];
	volatile u_int hart_mask[NWORKERS];
	volatile u_int global_counter;
};

int main(void) {
	int r;
	u_int pids[NWORKERS];

	debugf("testsmp: allocating shared stats page...\n");
	r = syscall_mem_alloc(0, (void *)SHARED_VA, PTE_U | PTE_R | PTE_W | PTE_D | PTE_LIBRARY);
	if (r < 0) {
		user_panic("testsmp: syscall_mem_alloc: %d", r);
	}
	memset((void *)SHARED_VA, 0, BY2PG);

	debugf("testsmp: spawning %d worker processes...\n", NWORKERS);
	for (int w = 0; w < NWORKERS; w++) {
		int pid = fork();
		if (pid < 0) {
			user_panic("testsmp: fork failed: %d", pid);
		}
		if (pid == 0) {
			u_int sum = 0;
			u_int mask = 0;
			for (u_int i = 0; i < WORK_ITERS; i++) {
				sum += (i ^ (u_int)w);
				if ((i & 0x3FFF) == 0) {
					int h = env->env_cpu;
					if (h >= 0 && h < 32) {
						mask |= (1U << h);
					}
					__sync_fetch_and_add(&SHARED_VA->global_counter, 1);
				}
			}
			SHARED_VA->checksum[w] = sum;
			SHARED_VA->hart_mask[w] = mask;
			SHARED_VA->done[w] = 1;
			debugf("testsmp: worker %d (env %08x) finished on hart_mask=0x%x\n",
			       w, env->env_id, mask);
			exit();
		}
		pids[w] = pid;
	}

	for (int w = 0; w < NWORKERS; w++) {
		wait(pids[w]);
	}

	u_int all_harts = 0;
	for (int w = 0; w < NWORKERS; w++) {
		u_int expected = 0;
		for (u_int i = 0; i < WORK_ITERS; i++) {
			expected += (i ^ (u_int)w);
		}
		if (!SHARED_VA->done[w] || SHARED_VA->checksum[w] != expected) {
			user_panic("testsmp: worker %d corrupted (done=%u got=%08x want=%08x)",
				   w, SHARED_VA->done[w], SHARED_VA->checksum[w], expected);
		}
		all_harts |= SHARED_VA->hart_mask[w];
	}

	u_int expected_cnt = NWORKERS * ((WORK_ITERS + 0x3FFF) / 0x4000);
	if (SHARED_VA->global_counter != expected_cnt) {
		user_panic("testsmp: atomic counter mismatch: got %u want %u",
			   SHARED_VA->global_counter, expected_cnt);
	}

	debugf("testsmp: all %d workers verified! active hart_mask=0x%x atomic_cnt=%u\n",
	       NWORKERS, all_harts, SHARED_VA->global_counter);
	debugf("testsmp passed!\n");
	return 0;
}
