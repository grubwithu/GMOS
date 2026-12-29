#include <lib.h>

int resolve_path(const char *path, char *out) {
	if (path == NULL || out == NULL || path[0] == '\0') {
		return -E_BAD_PATH;
	}

	char work[MAXPATHLEN];
	int wlen = 0;

	if (path[0] != '/') {
		const char *cwd = (env && env->env_cwd[0] == '/') ? (const char *)env->env_cwd : "/";
		int clen = strlen(cwd);
		if (clen >= MAXPATHLEN) {
			return -E_BAD_PATH;
		}
		memcpy(work, cwd, clen);
		wlen = clen;
		if (wlen > 1 && work[wlen - 1] == '/') {
			wlen--;
		}
	} else {
		work[0] = '/';
		wlen = 1;
	}
	work[wlen] = '\0';

	const char *p = path;
	while (*p != '\0') {
		while (*p == '/') {
			p++;
		}
		if (*p == '\0') {
			break;
		}
		const char *start = p;
		while (*p != '/' && *p != '\0') {
			p++;
		}
		int clen = p - start;
		if (clen >= MAXNAMELEN) {
			return -E_BAD_PATH;
		}
		if (clen == 1 && start[0] == '.') {
			continue;
		}
		if (clen == 2 && start[0] == '.' && start[1] == '.') {
			if (wlen > 1) {
				while (wlen > 1 && work[wlen - 1] != '/') {
					wlen--;
				}
				if (wlen > 1 && work[wlen - 1] == '/') {
					wlen--;
				}
				work[wlen] = '\0';
			}
			continue;
		}
		if (wlen + 1 + clen >= MAXPATHLEN) {
			return -E_BAD_PATH;
		}
		if (wlen > 1 || work[0] != '/') {
			work[wlen++] = '/';
		}
		memcpy(work + wlen, start, clen);
		wlen += clen;
		work[wlen] = '\0';
	}

	if (wlen == 0) {
		work[0] = '/';
		work[1] = '\0';
	}
	strcpy(out, work);
	return 0;
}

char *getcwd(char *buf, size_t size) {
	if (buf == NULL || size == 0) {
		return NULL;
	}
	const char *cwd = (env && env->env_cwd[0] == '/') ? (const char *)env->env_cwd : "/";
	size_t len = strlen(cwd);
	if (len + 1 > size) {
		return NULL;
	}
	memcpy(buf, cwd, len + 1);
	return buf;
}

int chdir(const char *path) {
	char resolved[MAXPATHLEN];
	int r;
	if ((r = resolve_path(path, resolved)) < 0) {
		return r;
	}
	if (strlen(resolved) >= sizeof(env->env_cwd)) {
		return -E_BAD_PATH;
	}
	struct Stat st;
	if ((r = stat(resolved, &st)) < 0) {
		return r;
	}
	if (!st.st_isdir) {
		return -E_INVAL;
	}
	return syscall_chdir(resolved);
}
