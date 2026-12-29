#include <lib.h>

#define NBLOCKS 64

int main(void) {
	debugf("testmalloc: starting heap allocator tests...\n");

	// 1. Small allocations & pattern verification
	u_int *ptrs[NBLOCKS];
	for (int i = 0; i < NBLOCKS; i++) {
		size_t sz = (i + 1) * 24;
		ptrs[i] = (u_int *)malloc(sz);
		user_assert(ptrs[i] != NULL);
		user_assert(((u_long)ptrs[i] & 15) == 0);
		u_int words = sz / sizeof(u_int);
		for (u_int w = 0; w < words; w++) {
			ptrs[i][w] = (u_int)(0xA5000000UL | (i << 12) | w);
		}
	}

	for (int i = 0; i < NBLOCKS; i++) {
		size_t sz = (i + 1) * 24;
		u_int words = sz / sizeof(u_int);
		for (u_int w = 0; w < words; w++) {
			user_assert(ptrs[i][w] == (u_int)(0xA5000000UL | (i << 12) | w));
		}
	}

	// 2. Free odd/even to exercise forward & backward coalescing
	for (int i = 0; i < NBLOCKS; i += 2) {
		free(ptrs[i]);
	}
	for (int i = 1; i < NBLOCKS; i += 2) {
		free(ptrs[i]);
	}

	// 3. Large multi-page allocation & realloc
	u_char *big = (u_char *)calloc(12000, 1);
	user_assert(big != NULL);
	for (int i = 0; i < 12000; i++) {
		user_assert(big[i] == 0);
		big[i] = (u_char)(i & 0xFF);
	}

	big = (u_char *)realloc(big, 24000);
	user_assert(big != NULL);
	for (int i = 0; i < 12000; i++) {
		user_assert(big[i] == (u_char)(i & 0xFF));
	}
	free(big);

	// 4. COW isolation across fork
	int *shared_test = (int *)malloc(128);
	user_assert(shared_test != NULL);
	shared_test[0] = 42;
	int pid = fork();
	user_assert(pid >= 0);
	if (pid == 0) {
		user_assert(shared_test[0] == 42);
		shared_test[0] = 999;
		free(shared_test);
		return 7; // also exercises exit code propagation!
	}
	int status = 0;
	waitpid(pid, &status);
	user_assert(status == 7);
	user_assert(shared_test[0] == 42);
	free(shared_test);

	debugf("testmalloc passed!\n");
	return 0;
}
