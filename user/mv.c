#include <lib.h>

static char mvbuf[4096];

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
		printf("usage: mv src dst\n");
		return 1;
	}

	char src_res[MAXPATHLEN], dst_res[MAXPATHLEN], dst_path[MAXPATHLEN];
	struct Stat st;

	if (stat(argv[2], &st) == 0 && st.st_isdir) {
		const char *bn = base_name(argv[1]);
		int dl = strlen(argv[2]);
		strcpy(dst_path, argv[2]);
		if (dl > 0 && dst_path[dl - 1] != '/') {
			dst_path[dl++] = '/';
		}
		strcpy(dst_path + dl, bn);
	} else {
		strcpy(dst_path, argv[2]);
	}

	if (resolve_path(argv[1], src_res) == 0 &&
	    resolve_path(dst_path, dst_res) == 0 &&
	    strcmp(src_res, dst_res) == 0) {
		return 0;
	}

	int sfd = open(argv[1], O_RDONLY);
	if (sfd < 0) {
		printf("mv: cannot open '%s': %d\n", argv[1], sfd);
		return 1;
	}
	int dfd = open(dst_path, O_WRONLY | O_CREAT | O_TRUNC);
	if (dfd < 0) {
		printf("mv: cannot create '%s': %d\n", dst_path, dfd);
		close(sfd);
		return 1;
	}

	int n;
	while ((n = read(sfd, mvbuf, sizeof(mvbuf))) > 0) {
		if (write(dfd, mvbuf, n) != n) {
			printf("mv: write error on '%s'\n", dst_path);
			close(sfd);
			close(dfd);
			return 1;
		}
	}
	close(sfd);
	close(dfd);
	if (n < 0) {
		return 1;
	}

	int r = remove(argv[1]);
	if (r < 0) {
		printf("mv: failed to remove '%s': %d\n", argv[1], r);
		return 1;
	}
	return 0;
}
