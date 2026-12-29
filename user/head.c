#include <lib.h>

static int parse_int(const char *s) {
	int v = 0;
	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (*s - '0');
		s++;
	}
	return v;
}

static int head_fd(int fd, int max_lines) {
	char c;
	int lines = 0;
	while (lines < max_lines && read(fd, &c, 1) == 1) {
		write(1, &c, 1);
		if (c == '\n') {
			lines++;
		}
	}
	return 0;
}

int main(int argc, char **argv) {
	int nlines = 10;
	ARGBEGIN {
	case 'n': {
		char *arg = ARGF();
		if (!arg) {
			printf("usage: head [-n lines] [file...]\n");
			return 1;
		}
		nlines = parse_int(arg);
		break;
	}
	default:
		printf("usage: head [-n lines] [file...]\n");
		return 1;
	}
	ARGEND

	if (argc == 0) {
		return head_fd(0, nlines);
	}

	int status = 0;
	for (int i = 0; i < argc; i++) {
		int fd = open(argv[i], O_RDONLY);
		if (fd < 0) {
			printf("head: cannot open '%s': %d\n", argv[i], fd);
			status = 1;
			continue;
		}
		if (argc > 1) {
			printf("==> %s <==\n", argv[i]);
		}
		head_fd(fd, nlines);
		close(fd);
	}
	return status;
}
