#include <lib.h>

static char to_lower(char c) {
	return (c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c;
}

static int contains_sub(const char *hay, const char *needle, int icase) {
	if (*needle == '\0') {
		return 1;
	}
	for (int i = 0; hay[i] != '\0'; i++) {
		int j = 0;
		while (needle[j] != '\0' && hay[i + j] != '\0') {
			char a = icase ? to_lower(hay[i + j]) : hay[i + j];
			char b = icase ? to_lower(needle[j]) : needle[j];
			if (a != b) {
				break;
			}
			j++;
		}
		if (needle[j] == '\0') {
			return 1;
		}
	}
	return 0;
}

static int grep_fd(int fd, const char *pattern, const char *fname,
		   int show_fname, int nflag, int vflag, int iflag) {
	char line[512];
	int len = 0;
	int lineno = 0;
	int matched_any = 0;
	char c;

	for (;;) {
		int r = read(fd, &c, 1);
		if (r == 1 && c != '\n' && len < (int)sizeof(line) - 1) {
			if (c != '\r') {
				line[len++] = c;
			}
			continue;
		}
		if (r <= 0 && len == 0) {
			break;
		}
		line[len] = '\0';
		lineno++;

		int hit = contains_sub(line, pattern, iflag);
		if (vflag) {
			hit = !hit;
		}
		if (hit) {
			matched_any = 1;
			if (show_fname) {
				printf("%s:", fname);
			}
			if (nflag) {
				printf("%d:", lineno);
			}
			printf("%s\n", line);
		}
		len = 0;
		if (r <= 0) {
			break;
		}
	}
	return matched_any;
}

int main(int argc, char **argv) {
	int nflag = 0, vflag = 0, iflag = 0;
	ARGBEGIN {
	case 'n':
		nflag = 1;
		break;
	case 'v':
		vflag = 1;
		break;
	case 'i':
		iflag = 1;
		break;
	default:
		printf("usage: grep [-inv] pattern [file...]\n");
		return 2;
	}
	ARGEND

	if (argc < 1) {
		printf("usage: grep [-inv] pattern [file...]\n");
		return 2;
	}

	const char *pattern = argv[0];
	if (argc == 1) {
		return grep_fd(0, pattern, "", 0, nflag, vflag, iflag) ? 0 : 1;
	}

	int any = 0;
	int show_fname = (argc > 2);
	for (int i = 1; i < argc; i++) {
		int fd = open(argv[i], O_RDONLY);
		if (fd < 0) {
			printf("grep: cannot open '%s': %d\n", argv[i], fd);
			continue;
		}
		if (grep_fd(fd, pattern, argv[i], show_fname, nflag, vflag, iflag)) {
			any = 1;
		}
		close(fd);
	}
	return any ? 0 : 1;
}
