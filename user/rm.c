#include <lib.h>

static int rm_target(const char *path, int force, int recursive) {
	struct Stat st;
	int r = stat(path, &st);
	if (r < 0) {
		if (force && r == -E_NOT_FOUND) {
			return 0;
		}
		printf("rm: cannot remove '%s': %d\n", path, r);
		return 1;
	}

	if (st.st_isdir) {
		if (!recursive) {
			printf("rm: cannot remove '%s': Is a directory (use -r)\n", path);
			return 1;
		}
		int dfd = open(path, O_RDONLY);
		if (dfd >= 0) {
			struct File f;
			while (readn(dfd, &f, sizeof(f)) == sizeof(f)) {
				if (f.f_name[0] == '\0' ||
				    strcmp(f.f_name, ".") == 0 ||
				    strcmp(f.f_name, "..") == 0) {
					continue;
				}
				char child[MAXPATHLEN];
				int pl = strlen(path);
				int nl = strlen(f.f_name);
				if (pl + 1 + nl < MAXPATHLEN) {
					strcpy(child, path);
					if (pl > 0 && child[pl - 1] != '/') {
						child[pl++] = '/';
					}
					strcpy(child + pl, f.f_name);
					rm_target(child, force, recursive);
				}
			}
			close(dfd);
		}
	}

	r = remove(path);
	if (r < 0 && !(force && r == -E_NOT_FOUND)) {
		printf("rm: failed to remove '%s': %d\n", path, r);
		return 1;
	}
	return 0;
}

int main(int argc, char **argv) {
	int fflag = 0;
	int rflag = 0;
	ARGBEGIN {
	case 'f':
		fflag = 1;
		break;
	case 'r':
	case 'R':
		rflag = 1;
		break;
	default:
		printf("usage: rm [-fr] file...\n");
		return 1;
	}
	ARGEND

	if (argc == 0) {
		if (fflag) {
			return 0;
		}
		printf("usage: rm [-fr] file...\n");
		return 1;
	}

	int status = 0;
	for (int i = 0; i < argc; i++) {
		if (rm_target(argv[i], fflag, rflag) != 0) {
			status = 1;
		}
	}
	return status;
}
