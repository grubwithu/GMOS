#include <lib.h>

int resolve_path(const char *path, char *out) {
	/* Normalize 'path' into canonical absolute path 'out' (no trailing '/' except "/"):
	 * Step 1: Reject NULL or empty 'path' with -E_BAD_PATH. Initialize working buffer
	 *         from "/" if path[0] == '/', else from env->env_cwd (defaulting to "/").
	 * Step 2: Split 'path' by '/':
	 *         - Skip empty components and "."
	 *         - On "..", pop the last path component from working buffer (clamped at "/")
	 *         - Otherwise check component length < MAXNAMELEN and total < MAXPATHLEN,
	 *           then append "/<component>".
	 * Step 3: Copy normalized result to 'out' and return 0.
	 */
	/* Exercise EL2.3: Your code here. */
	if (path == NULL || out == NULL || path[0] == '\0') {
		return -E_BAD_PATH;
	}
	strcpy(out, path);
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
