#include <lib.h>

int main(int argc, char **argv) {
	if (argc < 2) {
		printf("usage: touch file...\n");
		return 1;
	}
	int status = 0;
	for (int i = 1; i < argc; i++) {
		int fd = open(argv[i], O_WRONLY | O_CREAT);
		if (fd < 0) {
			printf("touch: cannot touch '%s': %d\n", argv[i], fd);
			status = 1;
		} else {
			close(fd);
		}
	}
	return status;
}
