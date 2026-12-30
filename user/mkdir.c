#include <lib.h>

static int mkdir_one(const char *path, int parents) {
	char resolved[MAXPATHLEN];
	int r;
	if ((r = resolve_path(path, resolved)) < 0) {
		return r;
	}

	if (parents) {
		int len = strlen(resolved);
		for (int i = 1; i <= len; i++) {
			if (resolved[i] == '/' || resolved[i] == '\0') {
				char saved = resolved[i];
				resolved[i] = '\0';
				struct Stat st;
				if (stat(resolved, &st) < 0) {
					int fd = open(resolved, O_WRONLY | O_CREAT | O_MKDIR);
					if (fd < 0) {
						resolved[i] = saved;
						return fd;
					}
					close(fd);
				} else if (!st.st_isdir) {
					resolved[i] = saved;
					return -E_FILE_EXISTS;
				}
				resolved[i] = saved;
			}
		}
		return 0;
	}

	struct Stat st;
	if (stat(resolved, &st) == 0) {
		return -E_FILE_EXISTS;
	}
	int fd = open(resolved, O_WRONLY | O_CREAT | O_MKDIR);
	if (fd < 0) {
		return fd;
	}
	close(fd);
	return 0;
}

int main(int argc, char **argv) {
	int pflag = 0;
	ARGBEGIN {
	case 'p':
		pflag = 1;
		break;
	default:
		printf("usage: mkdir [-p] dir...\n");
		return 1;
	}
	ARGEND

	if (argc == 0) {
		printf("usage: mkdir [-p] dir...\n");
		return 1;
	}

	int status = 0;
	for (int i = 0; i < argc; i++) {
		int r = mkdir_one(argv[i], pflag);
		if (r < 0) {
			printf("mkdir: cannot create '%s': %d\n", argv[i], r);
			status = 1;
		}
	}
	return status;
}
