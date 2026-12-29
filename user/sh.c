#include <args.h>
#include <lib.h>

#define MAXARGS 128
#define MAXLINE 1024
#define MAXVARS 32
#define VARNAME_LEN 32
#define VARVAL_LEN 128

struct ShellVar {
	char name[VARNAME_LEN];
	char val[VARVAL_LEN];
	int used;
};

static struct ShellVar vars[MAXVARS];
static int last_status = 0;

static const char *builtins[] = {
    "cd", "pwd", "export", "unset", "env", "history", "clear", "help", "exit", "true", "false", NULL
};

static const char *var_get(const char *name) {
	for (int i = 0; i < MAXVARS; i++) {
		if (vars[i].used && strcmp(vars[i].name, name) == 0) {
			return vars[i].val;
		}
	}
	return NULL;
}

static void var_set(const char *name, const char *val) {
	int free_slot = -1;
	for (int i = 0; i < MAXVARS; i++) {
		if (vars[i].used && strcmp(vars[i].name, name) == 0) {
			int l = strlen(val);
			if (l >= VARVAL_LEN) {
				l = VARVAL_LEN - 1;
			}
			memcpy(vars[i].val, val, l);
			vars[i].val[l] = '\0';
			return;
		}
		if (!vars[i].used && free_slot < 0) {
			free_slot = i;
		}
	}
	if (free_slot >= 0) {
		int nl = strlen(name);
		if (nl >= VARNAME_LEN) {
			nl = VARNAME_LEN - 1;
		}
		memcpy(vars[free_slot].name, name, nl);
		vars[free_slot].name[nl] = '\0';
		int vl = strlen(val);
		if (vl >= VARVAL_LEN) {
			vl = VARVAL_LEN - 1;
		}
		memcpy(vars[free_slot].val, val, vl);
		vars[free_slot].val[vl] = '\0';
		vars[free_slot].used = 1;
	}
}

static void var_unset(const char *name) {
	for (int i = 0; i < MAXVARS; i++) {
		if (vars[i].used && strcmp(vars[i].name, name) == 0) {
			vars[i].used = 0;
		}
	}
}

static int int_to_str(int v, char *out) {
	char tmp[16];
	int n = 0, neg = 0;
	u_int uv;
	if (v < 0) {
		neg = 1;
		uv = (u_int)(-v);
	} else {
		uv = (u_int)v;
	}
	if (uv == 0) {
		tmp[n++] = '0';
	} else {
		while (uv > 0) {
			tmp[n++] = '0' + (uv % 10);
			uv /= 10;
		}
	}
	int k = 0;
	if (neg) {
		out[k++] = '-';
	}
	while (n > 0) {
		out[k++] = tmp[--n];
	}
	out[k] = '\0';
	return k;
}

static int is_ident_char(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
	       (c >= '0' && c <= '9') || c == '_';
}

/* Expand $VAR, ${VAR}, $?, $$ outside single quotes, and strip quotes. */
static void expand_word(const char *src, char *dst, int max_out) {
	int out = 0;
	int in_sq = 0;
	int in_dq = 0;

	for (int i = 0; src[i] != '\0' && out < max_out - 1;) {
		char c = src[i];
		if (c == '\'' && !in_dq) {
			in_sq = !in_sq;
			i++;
			continue;
		}
		if (c == '"' && !in_sq) {
			in_dq = !in_dq;
			i++;
			continue;
		}
		if (c == '$' && !in_sq) {
			i++;
			if (src[i] == '?') {
				i++;
				char num[16];
				int nl = int_to_str(last_status, num);
				for (int k = 0; k < nl && out < max_out - 1; k++) {
					dst[out++] = num[k];
				}
				continue;
			}
			if (src[i] == '$') {
				i++;
				char num[16];
				int nl = int_to_str((int)env->env_id, num);
				for (int k = 0; k < nl && out < max_out - 1; k++) {
					dst[out++] = num[k];
				}
				continue;
			}
			int braced = 0;
			if (src[i] == '{') {
				braced = 1;
				i++;
			}
			char vname[VARNAME_LEN];
			int vn = 0;
			while (is_ident_char(src[i]) && vn < VARNAME_LEN - 1) {
				vname[vn++] = src[i++];
			}
			vname[vn] = '\0';
			if (braced && src[i] == '}') {
				i++;
			}
			if (vn == 0) {
				dst[out++] = '$';
				continue;
			}
			const char *val = var_get(vname);
			if (val) {
				for (int k = 0; val[k] != '\0' && out < max_out - 1; k++) {
					dst[out++] = val[k];
				}
			}
			continue;
		}
		dst[out++] = src[i++];
	}
	dst[out] = '\0';
}

/* Tab completion callback */
static int starts_with(const char *s, const char *prefix) {
	while (*prefix) {
		if (*s++ != *prefix++) {
			return 0;
		}
	}
	return 1;
}

static int add_unique_match(char matches[][128], int count, int max_matches, const char *cand) {
	for (int i = 0; i < count; i++) {
		if (strcmp(matches[i], cand) == 0) {
			return count;
		}
	}
	if (count < max_matches && strlen(cand) < 127) {
		strcpy(matches[count], cand);
		count++;
	}
	return count;
}

static int sh_completer(const char *buf, int pos, char matches[][128], int max_matches) {
	int tok_start = pos;
	while (tok_start > 0 && buf[tok_start - 1] != ' ' && buf[tok_start - 1] != '\t' &&
	       buf[tok_start - 1] != '|' && buf[tok_start - 1] != ';' &&
	       buf[tok_start - 1] != '&' && buf[tok_start - 1] != '<' &&
	       buf[tok_start - 1] != '>') {
		tok_start--;
	}

	// Determine whether this token is in command position
	int scan = tok_start - 1;
	while (scan >= 0 && (buf[scan] == ' ' || buf[scan] == '\t')) {
		scan--;
	}
	int is_cmd = (scan < 0 || buf[scan] == '|' || buf[scan] == ';' || buf[scan] == '&');

	char token[128];
	int tlen = pos - tok_start;
	if (tlen >= 127) {
		return 0;
	}
	memcpy(token, buf + tok_start, tlen);
	token[tlen] = '\0';

	// Split token into dir part and filename prefix
	char dir_path[MAXPATHLEN];
	const char *prefix = token;
	int last_slash = -1;
	for (int i = 0; i < tlen; i++) {
		if (token[i] == '/') {
			last_slash = i;
		}
	}

	int count = 0;
	if (last_slash >= 0) {
		is_cmd = 0;
		if (last_slash == 0) {
			strcpy(dir_path, "/");
		} else {
			memcpy(dir_path, token, last_slash);
			dir_path[last_slash] = '\0';
		}
		prefix = token + last_slash + 1;
	} else {
		getcwd(dir_path, sizeof(dir_path));
	}

	if (is_cmd && last_slash < 0) {
		for (int i = 0; builtins[i] != NULL; i++) {
			if (starts_with(builtins[i], prefix)) {
				count = add_unique_match(matches, count, max_matches, builtins[i]);
			}
		}
		int rfd = open("/", O_RDONLY);
		if (rfd >= 0) {
			struct File f;
			while (readn(rfd, &f, sizeof(f)) == sizeof(f)) {
				if (f.f_name[0] == '\0' || f.f_type == FTYPE_DIR) {
					continue;
				}
				int nl = strlen(f.f_name);
				if (nl > 2 && f.f_name[nl - 2] == '.' && f.f_name[nl - 1] == 'b') {
					char stripped[128];
					memcpy(stripped, f.f_name, nl - 2);
					stripped[nl - 2] = '\0';
					if (starts_with(stripped, prefix)) {
						count = add_unique_match(matches, count, max_matches, stripped);
					}
				}
			}
			close(rfd);
		}
	}

	int dfd = open(dir_path, O_RDONLY);
	if (dfd >= 0) {
		struct File f;
		while (readn(dfd, &f, sizeof(f)) == sizeof(f)) {
			if (f.f_name[0] != '\0' && starts_with(f.f_name, prefix)) {
				char cand[128];
				int nl = strlen(f.f_name);
				if (nl < 126) {
					strcpy(cand, f.f_name);
					if (f.f_type == FTYPE_DIR) {
						cand[nl] = '/';
						cand[nl + 1] = '\0';
					}
					count = add_unique_match(matches, count, max_matches, cand);
				}
			}
		}
		close(dfd);
	}
	return count;
}

/* Tokenizer supporting: words, quotes, <, >, >> ('A'), |, && ('N'), || ('O'), ;, & */
enum {
	TOK_END = 0,
	TOK_WORD = 'w',
	TOK_LT = '<',
	TOK_GT = '>',
	TOK_APPEND = 'A',
	TOK_PIPE = '|',
	TOK_SEMI = ';',
	TOK_AMP = '&',
	TOK_AND = 'N',
	TOK_OR = 'O',
};

#define WHITESPACE " \t\r\n"
#define SYMBOLS "<|>&;"

struct Lexer {
	char *p;
	char *tok_pool;
	int pool_off;
};

static int next_token(struct Lexer *lx, char **out_word) {
	*out_word = NULL;
	if (lx->p == NULL) {
		return TOK_END;
	}
	while (*lx->p && strchr(WHITESPACE, *lx->p)) {
		lx->p++;
	}
	if (*lx->p == '\0' || *lx->p == '#') {
		return TOK_END;
	}
	if (lx->p[0] == '>' && lx->p[1] == '>') {
		lx->p += 2;
		return TOK_APPEND;
	}
	if (lx->p[0] == '&' && lx->p[1] == '&') {
		lx->p += 2;
		return TOK_AND;
	}
	if (lx->p[0] == '|' && lx->p[1] == '|') {
		lx->p += 2;
		return TOK_OR;
	}
	if (strchr(SYMBOLS, *lx->p)) {
		int t = *lx->p;
		lx->p++;
		return t;
	}

	char *dst = lx->tok_pool + lx->pool_off;
	int wlen = 0;
	while (*lx->p && !strchr(WHITESPACE SYMBOLS, *lx->p)) {
		if (*lx->p == '\'' || *lx->p == '"') {
			char q = *lx->p;
			dst[wlen++] = *lx->p++;
			while (*lx->p && *lx->p != q) {
				dst[wlen++] = *lx->p++;
			}
			if (*lx->p == q) {
				dst[wlen++] = *lx->p++;
			}
		} else {
			dst[wlen++] = *lx->p++;
		}
	}
	dst[wlen] = '\0';
	lx->pool_off += wlen + 1;
	*out_word = dst;
	return TOK_WORD;
}

struct SimpleCmd {
	char *argv[MAXARGS];
	int argc;
	char *infile;
	char *outfile;
	int append;
};

#define MAX_PIPE_CMDS 8

struct Pipeline {
	struct SimpleCmd cmds[MAX_PIPE_CMDS];
	int ncmds;
};

static int is_builtin(const char *cmd) {
	for (int i = 0; builtins[i] != NULL; i++) {
		if (strcmp(cmd, builtins[i]) == 0) {
			return 1;
		}
	}
	return 0;
}

static int run_builtin(int argc, char **argv) {
	if (strcmp(argv[0], "true") == 0) {
		return 0;
	}
	if (strcmp(argv[0], "false") == 0) {
		return 1;
	}
	if (strcmp(argv[0], "pwd") == 0) {
		char cwd[MAXPATHLEN];
		getcwd(cwd, sizeof(cwd));
		printf("%s\n", cwd);
		return 0;
	}
	if (strcmp(argv[0], "cd") == 0) {
		const char *target = (argc > 1) ? argv[1] : "/";
		int r = chdir(target);
		if (r < 0) {
			printf("cd: %s: error %d\n", target, r);
			return 1;
		}
		var_set("PWD", (const char *)env->env_cwd);
		return 0;
	}
	if (strcmp(argv[0], "export") == 0) {
		if (argc == 1) {
			for (int i = 0; i < MAXVARS; i++) {
				if (vars[i].used) {
					printf("export %s=\"%s\"\n", vars[i].name, vars[i].val);
				}
			}
			return 0;
		}
		for (int a = 1; a < argc; a++) {
			const char *eq = strchr(argv[a], '=');
			if (eq) {
				char k[VARNAME_LEN];
				int kl = eq - argv[a];
				if (kl >= VARNAME_LEN) {
					kl = VARNAME_LEN - 1;
				}
				memcpy(k, argv[a], kl);
				k[kl] = '\0';
				var_set(k, eq + 1);
			} else {
				var_set(argv[a], "");
			}
		}
		return 0;
	}
	if (strcmp(argv[0], "unset") == 0) {
		for (int a = 1; a < argc; a++) {
			var_unset(argv[a]);
		}
		return 0;
	}
	if (strcmp(argv[0], "env") == 0) {
		printf("PWD=%s\n", (const char *)env->env_cwd);
		for (int i = 0; i < MAXVARS; i++) {
			if (vars[i].used && strcmp(vars[i].name, "PWD") != 0) {
				printf("%s=%s\n", vars[i].name, vars[i].val);
			}
		}
		return 0;
	}
	if (strcmp(argv[0], "history") == 0) {
		readline_print_history();
		return 0;
	}
	if (strcmp(argv[0], "clear") == 0) {
		printf("\x1b[2J\x1b[H");
		return 0;
	}
	if (strcmp(argv[0], "help") == 0) {
		printf("GMOS Shell built-ins:\n");
		printf("  cd [dir], pwd, export [K=V], unset K, env, history, clear, help, exit\n");
		printf("Operators: |  <  >  >>  &&  ||  ;  &  $VAR  $?\n");
		return 0;
	}
	if (strcmp(argv[0], "exit") == 0) {
		int code = 0;
		if (argc > 1) {
			for (int i = 0; argv[1][i] >= '0' && argv[1][i] <= '9'; i++) {
				code = code * 10 + (argv[1][i] - '0');
			}
		}
		exit_code(code);
	}
	return 1;
}

static int apply_redirs(struct SimpleCmd *sc) {
	if (sc->infile) {
		int fd = open(sc->infile, O_RDONLY);
		if (fd < 0) {
			debugf("failed to open '%s'\n", sc->infile);
			return -1;
		}
		if (fd != 0) {
			dup(fd, 0);
			close(fd);
		}
	}
	if (sc->outfile) {
		int mode = sc->append ? (O_WRONLY | O_CREAT) : (O_WRONLY | O_CREAT | O_TRUNC);
		int fd = open(sc->outfile, mode);
		if (fd < 0) {
			debugf("failed to open '%s'\n", sc->outfile);
			return -1;
		}
		if (sc->append) {
			struct Stat st;
			if (fstat(fd, &st) == 0) {
				seek(fd, st.st_size);
			}
		}
		if (fd != 1) {
			dup(fd, 1);
			close(fd);
		}
	}
	return 0;
}

static int exec_single_cmd(struct SimpleCmd *sc) {
	if (apply_redirs(sc) < 0) {
		return 1;
	}
	if (is_builtin(sc->argv[0])) {
		return run_builtin(sc->argc, sc->argv);
	}
	int child = spawn(sc->argv[0], sc->argv);
	if (child < 0) {
		debugf("spawn %s: %d\n", sc->argv[0], child);
		return 127;
	}
	int status = 0;
	waitpid(child, &status);
	return status;
}

static int exec_pipeline(struct Pipeline *pl, int background) {
	if (pl->ncmds == 0 || pl->cmds[0].argc == 0) {
		return 0;
	}

	// Fast path: single foreground built-in without redirections runs in main shell process
	if (!background && pl->ncmds == 1 && is_builtin(pl->cmds[0].argv[0]) &&
	    pl->cmds[0].infile == NULL && pl->cmds[0].outfile == NULL) {
		return run_builtin(pl->cmds[0].argc, pl->cmds[0].argv);
	}

	if (background) {
		int bg = fork();
		if (bg < 0) {
			debugf("fork: %d\n", bg);
			return 1;
		}
		if (bg > 0) {
			return 0;
		}
	}

	if (pl->ncmds == 1) {
		int sub = fork();
		if (sub < 0) {
			debugf("fork: %d\n", sub);
			return 1;
		}
		if (sub == 0) {
			int st = exec_single_cmd(&pl->cmds[0]);
			close_all();
			exit_code(st);
		}
		if (background) {
			exit_code(0);
		}
		int status = 0;
		waitpid(sub, &status);
		return status;
	}

	int pids[MAX_PIPE_CMDS];
	int prev_read = -1;

	for (int i = 0; i < pl->ncmds; i++) {
		int p[2] = {-1, -1};
		if (i < pl->ncmds - 1) {
			int r = pipe(p);
			if (r < 0) {
				debugf("pipe: %d\n", r);
				return 1;
			}
		}
		int pid = fork();
		if (pid < 0) {
			debugf("fork: %d\n", pid);
			return 1;
		}
		if (pid == 0) {
			if (prev_read >= 0) {
				dup(prev_read, 0);
				close(prev_read);
			}
			if (p[1] >= 0) {
				dup(p[1], 1);
				close(p[1]);
			}
			if (p[0] >= 0) {
				close(p[0]);
			}
			int st = exec_single_cmd(&pl->cmds[i]);
			close_all();
			exit_code(st);
		}
		pids[i] = pid;
		if (prev_read >= 0) {
			close(prev_read);
		}
		if (p[1] >= 0) {
			close(p[1]);
		}
		prev_read = p[0];
	}

	int last_st = 0;
	for (int i = 0; i < pl->ncmds; i++) {
		int st = 0;
		waitpid(pids[i], &st);
		last_st = st;
	}
	if (background) {
		exit_code(last_st);
	}
	return last_st;
}

static void expand_pipeline(struct Pipeline *pl, char *exp_pool, int pool_sz) {
	int off = 0;
	for (int c = 0; c < pl->ncmds; c++) {
		struct SimpleCmd *sc = &pl->cmds[c];
		for (int a = 0; a < sc->argc; a++) {
			int rem = pool_sz - off;
			if (rem <= 1) {
				break;
			}
			char *dst = exp_pool + off;
			expand_word(sc->argv[a], dst, rem);
			sc->argv[a] = dst;
			off += strlen(dst) + 1;
		}
		if (sc->infile) {
			int rem = pool_sz - off;
			if (rem > 1) {
				char *dst = exp_pool + off;
				expand_word(sc->infile, dst, rem);
				sc->infile = dst;
				off += strlen(dst) + 1;
			}
		}
		if (sc->outfile) {
			int rem = pool_sz - off;
			if (rem > 1) {
				char *dst = exp_pool + off;
				expand_word(sc->outfile, dst, rem);
				sc->outfile = dst;
				off += strlen(dst) + 1;
			}
		}
	}
}

static void eval_line(const char *raw_line) {
	static char exp_pool[MAXLINE * 2];
	static char pool[MAXLINE * 2];

	struct Lexer lx;
	lx.p = (char *)raw_line;
	lx.tok_pool = pool;
	lx.pool_off = 0;

	int next_cond = 0; // 0 = unconditional, TOK_AND, TOK_OR
	char *word;
	int tok = next_token(&lx, &word);

	while (tok != TOK_END) {
		struct Pipeline pl;
		memset(&pl, 0, sizeof(pl));
		pl.ncmds = 1;

		while (tok != TOK_END && tok != TOK_SEMI && tok != TOK_AMP &&
		       tok != TOK_AND && tok != TOK_OR) {
			struct SimpleCmd *sc = &pl.cmds[pl.ncmds - 1];
			if (tok == TOK_WORD) {
				if (sc->argc < MAXARGS - 1) {
					sc->argv[sc->argc++] = word;
				}
				tok = next_token(&lx, &word);
			} else if (tok == TOK_LT) {
				tok = next_token(&lx, &word);
				if (tok != TOK_WORD) {
					debugf("syntax error: < not followed by word\n");
					last_status = 2;
					return;
				}
				sc->infile = word;
				tok = next_token(&lx, &word);
			} else if (tok == TOK_GT || tok == TOK_APPEND) {
				int is_app = (tok == TOK_APPEND);
				tok = next_token(&lx, &word);
				if (tok != TOK_WORD) {
					debugf("syntax error: > not followed by word\n");
					last_status = 2;
					return;
				}
				sc->outfile = word;
				sc->append = is_app;
				tok = next_token(&lx, &word);
			} else if (tok == TOK_PIPE) {
				sc->argv[sc->argc] = NULL;
				if (pl.ncmds >= MAX_PIPE_CMDS) {
					debugf("pipeline too deep\n");
					last_status = 2;
					return;
				}
				pl.ncmds++;
				tok = next_token(&lx, &word);
			} else {
				break;
			}
		}
		pl.cmds[pl.ncmds - 1].argv[pl.cmds[pl.ncmds - 1].argc] = NULL;

		int bg = (tok == TOK_AMP);
		int should_run = 1;
		if (next_cond == TOK_AND && last_status != 0) {
			should_run = 0;
		} else if (next_cond == TOK_OR && last_status == 0) {
			should_run = 0;
		}

		if (should_run && pl.cmds[0].argc > 0) {
			expand_pipeline(&pl, exp_pool, sizeof(exp_pool));
			last_status = exec_pipeline(&pl, bg);
		}

		if (tok == TOK_AND || tok == TOK_OR) {
			next_cond = tok;
			tok = next_token(&lx, &word);
		} else if (tok == TOK_SEMI || tok == TOK_AMP) {
			next_cond = 0;
			tok = next_token(&lx, &word);
		}
	}
}

static int readline_plain(char *buf, u_int n) {
	int r;
	for (u_int i = 0; i < n; i++) {
		if ((r = read(0, buf + i, 1)) != 1) {
			return -1;
		}
		if (buf[i] == '\r' || buf[i] == '\n') {
			buf[i] = '\0';
			return (int)i;
		}
	}
	buf[n - 1] = '\0';
	return (int)(n - 1);
}

static char linebuf[MAXLINE];

static void usage(void) {
	printf("usage: sh [-ix] [script-file]\n");
	exit_code(1);
}

int main(int argc, char **argv) {
	int r;
	int interactive = iscons(0);
	int echocmds = 0;

	var_set("PATH", "/");
	var_set("PWD", (const char *)env->env_cwd);

	if (interactive) {
		printf("\n:::::::::::::::::::::::::::::::::::::::::::::::::::::::::::::\n");
		printf("::                                                         ::\n");
		printf("::               GMOS Modern Shell (EL02)                  ::\n");
		printf("::     Line Editing | History | Tab | && || >> | $VAR      ::\n");
		printf("::                                                         ::\n");
		printf(":::::::::::::::::::::::::::::::::::::::::::::::::::::::::::::\n");
	}

	ARGBEGIN {
	case 'i':
		interactive = 1;
		break;
	case 'x':
		echocmds = 1;
		break;
	default:
		usage();
	}
	ARGEND

	if (argc > 1) {
		usage();
	}
	if (argc == 1) {
		close(0);
		if ((r = open(argv[0], O_RDONLY)) < 0) {
			user_panic("open %s: %d", argv[0], r);
		}
		user_assert(r == 0);
		interactive = 0;
	}

	for (;;) {
		int n;
		if (interactive && iscons(0)) {
			char prompt[320];
			char cwd[MAXPATHLEN];
			getcwd(cwd, sizeof(cwd));
			// Prompt ends with literal "$ " for automation compatibility
			int pl = 0;
			const char *p1 = "\n\x1b[1;32mgmos\x1b[0m:\x1b[1;34m";
			const char *p2 = "\x1b[0m$ ";
			strcpy(prompt + pl, p1);
			pl += strlen(p1);
			strcpy(prompt + pl, cwd);
			pl += strlen(cwd);
			strcpy(prompt + pl, p2);
			n = readline_edit(prompt, linebuf, sizeof(linebuf), sh_completer);
		} else {
			if (interactive) {
				printf("\n$ ");
			}
			n = readline_plain(linebuf, sizeof(linebuf));
		}

		if (n < 0) {
			break;
		}
		if (linebuf[0] == '\0' || linebuf[0] == '#') {
			continue;
		}
		if (interactive) {
			readline_add_history(linebuf);
		}
		if (echocmds) {
			printf("# %s\n", linebuf);
		}
		eval_line(linebuf);
	}
	return last_status;
}
