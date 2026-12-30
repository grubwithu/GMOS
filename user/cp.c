#include <lib.h>

static char cpbuf[4096];

static const char *base_name(const char *p) {
	const char *last = p;
	while (*p) {
		if (*p == '/' && *(p + 1) != '\0') {
			last = p + 1;
		}
		p++;
	}
	return last;
}

int main(int argc, char **argv) {
	if (argc != 3) {
		printf("usage: cp src dst\n");
		return 1;
	}

	const char *src = argv[1];
	char dst_path[MAXPATHLEN];
	struct Stat st;

	if (stat(argv[2], &st) == 0 && st.st_isdir) {
		const char *bn = base_name(src);
		int dl = strlen(argv[2]);
		strcpy(dst_path, argv[2]);
		if (dl > 0 && dst_path[dl - 1] != '/') {
			dst_path[dl++] = '/';
		}
		strcpy(dst_path + dl, bn);
	} else {
		strcpy(dst_path, argv[2]);
	}

	int sfd = open(src, O_RDONLY);
	if (sfd < 0) {
		printf("cp: cannot open '%s': %d\n", src, sfd);
		return 1;
	}
	int dfd = open(dst_path, O_WRONLY | O_CREAT | O_TRUNC);
	if (dfd < 0) {
		printf("cp: cannot create '%s': %d\n", dst_path, dfd);
		close(sfd);
		return 1;
	}

	int n;
	while ((n = read(sfd, cpbuf, sizeof(cpbuf))) > 0) {
		if (write(dfd, cpbuf, n) != n) {
			printf("cp: write error on '%s'\n", dst_path);
			close(sfd);
			close(dfd);
			return 1;
		}
	}

	close(sfd);
	close(dfd);
	return (n < 0) ? 1 : 0;
}
