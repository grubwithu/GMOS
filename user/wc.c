#include <lib.h>

static void wc_fd(int fd, const char *name, int lflag, int wflag, int cflag,
		  u_int *tl, u_int *tw, u_int *tc) {
	u_int lines = 0, words = 0, bytes = 0;
	int in_word = 0;
	char buf[512];
	int n;

	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		bytes += (u_int)n;
		for (int i = 0; i < n; i++) {
			char c = buf[i];
			if (c == '\n') {
				lines++;
			}
			if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
				in_word = 0;
			} else if (!in_word) {
				in_word = 1;
				words++;
			}
		}
	}

	if (lflag) {
		printf("%7u", lines);
	}
	if (wflag) {
		printf("%7u", words);
	}
	if (cflag) {
		printf("%7u", bytes);
	}
	if (name && name[0]) {
		printf(" %s", name);
	}
	printf("\n");

	*tl += lines;
	*tw += words;
	*tc += bytes;
}

int main(int argc, char **argv) {
	int lflag = 0, wflag = 0, cflag = 0;
	ARGBEGIN {
	case 'l':
		lflag = 1;
		break;
	case 'w':
		wflag = 1;
		break;
	case 'c':
		cflag = 1;
		break;
	default:
		printf("usage: wc [-lwc] [file...]\n");
		return 1;
	}
	ARGEND

	if (!lflag && !wflag && !cflag) {
		lflag = wflag = cflag = 1;
	}

	u_int tl = 0, tw = 0, tc = 0;
	if (argc == 0) {
		wc_fd(0, "", lflag, wflag, cflag, &tl, &tw, &tc);
		return 0;
	}

	int status = 0;
	for (int i = 0; i < argc; i++) {
		int fd = open(argv[i], O_RDONLY);
		if (fd < 0) {
			printf("wc: cannot open '%s': %d\n", argv[i], fd);
			status = 1;
			continue;
		}
		wc_fd(fd, argv[i], lflag, wflag, cflag, &tl, &tw, &tc);
		close(fd);
	}
	if (argc > 1) {
		if (lflag) printf("%7u", tl);
		if (wflag) printf("%7u", tw);
		if (cflag) printf("%7u", tc);
		printf(" total\n");
	}
	return status;
}
