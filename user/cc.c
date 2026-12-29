/*
 * GMOS Native Educational C Compiler (EL04: `cc`)
 *
 * Single-pass recursive-descent C compiler targeting RISC-V 32 (RV32IM, ilp32),
 * directly emitting standalone GMOS ELF32 executables with built-in C runtime.
 */

#include <env.h>
#include <fd.h>
#include <lib.h>
#include <mmu.h>
#include <pmap.h>

#include "cc/elf_out.h"
#include "cc/runtime.h"
#include "cc/rv32_emit.h"

/* Verify runtime.h ABI layout matches GMOS kernel/userland headers at compile time */
_Static_assert(sizeof(struct Page) == 12, "Page size mismatch with cc runtime");
_Static_assert(sizeof(struct Env) == 500, "Env size mismatch with cc runtime");
_Static_assert(__builtin_offsetof(struct Env, env_id) == 176, "Env.env_id offset");
_Static_assert(__builtin_offsetof(struct Env, env_ipc_value) == 208, "Env.env_ipc_value offset");
_Static_assert(__builtin_offsetof(struct Env, env_runs) == 232, "Env.env_runs offset");
_Static_assert(__builtin_offsetof(struct Env, env_cwd) == 244, "Env.env_cwd offset");
_Static_assert(__builtin_offsetof(struct Filefd, f_file.f_size) == 144, "Filefd.f_size offset");

/* ---------------- Limits & Data Structures ---------------- */

#define MAX_IDENT      64
#define MAX_MACROS     128
#define MAX_SRC_STACK  12
#define MAX_STRUCTS    48
#define MAX_FIELDS     256
#define MAX_GSYMS      512
#define MAX_LSYMS      256
#define MAX_PATCHES    128
#define MAX_LOOPS      32

/* Type encoding: bits 0..7 = base type, bits 8..15 = pointer indirection depth */
#define TY_VOID        0
#define TY_CHAR        1
#define TY_INT         2
#define TY_STRUCT_BASE 16
#define TY_PTR         0x100
#define BASE_TY(t)     ((t) & 0xFF)

struct Macro {
	char name[MAX_IDENT];
	char *body;
};

struct SrcFrame {
	const char *p;
	char filename[128];
	int line;
	int macro_idx; /* >= 0 if expanding a macro, -1 if file/prelude */
	char *owned_buf;
};

struct StructField {
	char name[MAX_IDENT];
	int ty;
	int is_array;
	int array_len;
	int offset;
};

struct StructDef {
	char name[MAX_IDENT];
	int first_field;
	int nfields;
	int size;
	int defined;
};

enum {
	SYM_ENUM = 1,
	SYM_GVAR = 2,
	SYM_FUNC = 3,
	SYM_LVAR = 4,
};

struct Sym {
	char name[MAX_IDENT];
	int kind;
	int ty;
	int is_array;
	int array_len;
	int is_bss;      /* for SYM_GVAR: 1 if in .bss, 0 if in .data */
	int val;         /* enum value, data/bss offset, code_idx, or fp_offset */
	int defined;     /* for SYM_FUNC */
	int is_variadic; /* for SYM_FUNC */
	int nparams;
	int param_tys[8];
};

struct DataPtrReloc {
	int at_data_off;
	int target_off;
	int target_is_bss;
};

struct ExprVal {
	int ty;
	int is_lval;
	int is_array;
};

struct LoopCtx {
	int has_cont_target;
	int cont_target;
	int cont_patches[MAX_PATCHES];
	int ncont;
	int break_patches[MAX_PATCHES];
	int nbreak;
};

/* Tokens */
enum {
	TK_EOF = 0,
	TK_NUM = 256,
	TK_STR,
	TK_IDENT,
	/* Keywords */
	TK_VOID,
	TK_CHAR,
	TK_INT,
	TK_UNSIGNED,
	TK_LONG,
	TK_CONST,
	TK_STATIC,
	TK_ENUM,
	TK_STRUCT,
	TK_IF,
	TK_ELSE,
	TK_WHILE,
	TK_FOR,
	TK_DO,
	TK_RETURN,
	TK_BREAK,
	TK_CONTINUE,
	TK_SIZEOF,
	/* Multi-char operators */
	TK_EQ,      /* == */
	TK_NE,      /* != */
	TK_LE,      /* <= */
	TK_GE,      /* >= */
	TK_SHL,     /* << */
	TK_SHR,     /* >> */
	TK_AND,     /* && */
	TK_OR,      /* || */
	TK_INC,     /* ++ */
	TK_DEC,     /* -- */
	TK_ARROW,   /* -> */
	TK_ELLIPSIS,/* ... */
	TK_ADDEQ,   /* += */
	TK_SUBEQ,   /* -= */
	TK_MULEQ,   /* *= */
	TK_DIVEQ,   /* /= */
	TK_MODEQ,   /* %= */
	TK_ANDEQ,   /* &= */
	TK_OREQ,    /* |= */
	TK_XOREQ,   /* ^= */
	TK_SHLEQ,   /* <<= */
	TK_SHREQ,   /* >>= */
};

static struct Macro macros[MAX_MACROS];
static int nmacros;

static struct SrcFrame src_stack[MAX_SRC_STACK];
static int src_top; /* index of active frame, -1 when empty */
static char main_src_dir[256];

static struct StructDef structs[MAX_STRUCTS];
static int nstructs;
static struct StructField sfields[MAX_FIELDS];
static int nsfields;

static struct Sym gsyms[MAX_GSYMS];
static int ngsyms;
static struct Sym lsyms[MAX_LSYMS];
static int nlsyms;

static struct DataPtrReloc dprelocs[256];
static int ndprelocs;

/* Current token state */
static int tok;
static int32_t tok_num;
static char tok_ident[MAX_IDENT];
static char tok_str[1024];
static int tok_str_len;

/* Current function codegen context */
static int cur_func_ret_ty;
static int cur_local_off; /* negative offset from s0, starts at -40 */
static int min_local_off; /* minimum (most negative) offset reached in function */
static int epilogue_patches[MAX_PATCHES];
static int nepilogue_patches;

static struct LoopCtx loop_stack[MAX_LOOPS];
static int loop_depth;

/* ---------------- Error Reporting & Helpers ---------------- */

static void cc_error(const char *msg) {
	const char *fn = (src_top >= 0) ? src_stack[src_top].filename : "<eof>";
	int ln = (src_top >= 0) ? src_stack[src_top].line : 0;
	printf("cc:%s:%d: error: %s\n", fn, ln, msg);
	exit_code(1);
}

static void cc_error_str(const char *msg, const char *detail) {
	const char *fn = (src_top >= 0) ? src_stack[src_top].filename : "<eof>";
	int ln = (src_top >= 0) ? src_stack[src_top].line : 0;
	printf("cc:%s:%d: error: %s '%s'\n", fn, ln, msg, detail);
	exit_code(1);
}

static char *cc_strdup(const char *s) {
	int l = strlen(s);
	char *p = (char *)malloc((size_t)l + 1);
	if (!p) {
		cc_error("out of memory");
	}
	memcpy(p, s, (size_t)l + 1);
	return p;
}

static char *read_entire_file(const char *path) {
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		return NULL;
	}
	struct Stat st;
	if (fstat(fd, &st) < 0 || st.st_isdir) {
		close(fd);
		return NULL;
	}
	char *buf = (char *)malloc(st.st_size + 2);
	if (!buf) {
		close(fd);
		cc_error("out of memory reading source");
	}
	int got = readn(fd, buf, st.st_size);
	close(fd);
	if (got < 0) {
		free(buf);
		return NULL;
	}
	buf[got] = '\n';
	buf[got + 1] = '\0';
	return buf;
}

static void push_source(const char *buf, char *owned, const char *filename, int line, int macro_idx) {
	if (src_top + 1 >= MAX_SRC_STACK) {
		cc_error("nested #include / macro depth exceeded");
	}
	src_top++;
	src_stack[src_top].p = buf;
	int fl = strlen(filename);
	if (fl >= 127) {
		fl = 127;
	}
	memcpy(src_stack[src_top].filename, filename, (size_t)fl);
	src_stack[src_top].filename[fl] = '\0';
	src_stack[src_top].line = line;
	src_stack[src_top].macro_idx = macro_idx;
	src_stack[src_top].owned_buf = owned;
}

static void pop_source(void) {
	if (src_top < 0) {
		return;
	}
	if (src_stack[src_top].owned_buf) {
		free(src_stack[src_top].owned_buf);
		src_stack[src_top].owned_buf = NULL;
	}
	src_top--;
}

static int is_alpha(char c) {
	return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static int is_alnum(char c) {
	return is_alpha(c) || (c >= '0' && c <= '9');
}

static int macro_is_active(int midx) {
	for (int i = 0; i <= src_top; i++) {
		if (src_stack[i].macro_idx == midx) {
			return 1;
		}
	}
	return 0;
}

static int find_macro(const char *name) {
	for (int i = nmacros - 1; i >= 0; i--) {
		if (strcmp(macros[i].name, name) == 0) {
			return i;
		}
	}
	return -1;
}

static void define_macro(const char *name, const char *body) {
	int idx = find_macro(name);
	if (idx >= 0) {
		free(macros[idx].body);
		macros[idx].body = cc_strdup(body);
		return;
	}
	if (nmacros >= MAX_MACROS) {
		cc_error("too many #define macros");
	}
	strcpy(macros[nmacros].name, name);
	macros[nmacros].body = cc_strdup(body);
	nmacros++;
}

static int is_builtin_header(const char *h) {
	return strcmp(h, "stdio.h") == 0 || strcmp(h, "stdlib.h") == 0 ||
	       strcmp(h, "string.h") == 0 || strcmp(h, "unistd.h") == 0 ||
	       strcmp(h, "stdint.h") == 0 || strcmp(h, "stddef.h") == 0 ||
	       strcmp(h, "gmos.h") == 0;
}

/* ---------------- Lexer & Preprocessor ---------------- */

static char parse_escape(const char **pp) {
	const char *p = *pp;
	char c = *p++;
	char out = c;
	if (c == 'n') out = '\n';
	else if (c == 't') out = '\t';
	else if (c == 'r') out = '\r';
	else if (c == '0') out = '\0';
	else if (c == '\\') out = '\\';
	else if (c == '\'') out = '\'';
	else if (c == '"') out = '"';
	else if (c == 'x') {
		int v = 0;
		for (int k = 0; k < 2; k++) {
			if (*p >= '0' && *p <= '9') v = v * 16 + (*p++ - '0');
			else if (*p >= 'a' && *p <= 'f') v = v * 16 + (*p++ - 'a' + 10);
			else if (*p >= 'A' && *p <= 'F') v = v * 16 + (*p++ - 'A' + 10);
			else break;
		}
		out = (char)v;
	}
	*pp = p;
	return out;
}

static void handle_preprocessor(void) {
	const char *p = src_stack[src_top].p;
	while (*p == ' ' || *p == '\t') {
		p++;
	}
	char dir[32];
	int dl = 0;
	while (is_alpha(*p) && dl < 31) {
		dir[dl++] = *p++;
	}
	dir[dl] = '\0';
	while (*p == ' ' || *p == '\t') {
		p++;
	}

	if (strcmp(dir, "define") == 0) {
		char mname[MAX_IDENT];
		int ml = 0;
		while (is_alnum(*p) && ml < MAX_IDENT - 1) {
			mname[ml++] = *p++;
		}
		mname[ml] = '\0';
		if (ml == 0) {
			cc_error("invalid #define macro name");
		}
		while (*p == ' ' || *p == '\t') {
			p++;
		}
		char body[512];
		int bl = 0;
		while (*p != '\0' && *p != '\n') {
			if (*p == '/' && p[1] == '/') {
				while (*p != '\0' && *p != '\n') p++;
				break;
			}
			if (*p != '\r' && bl < 510) {
				body[bl++] = *p;
			}
			p++;
		}
		while (bl > 0 && (body[bl - 1] == ' ' || body[bl - 1] == '\t')) {
			bl--;
		}
		body[bl] = '\0';
		if (*p == '\n') {
			p++;
			src_stack[src_top].line++;
		}
		src_stack[src_top].p = p;
		define_macro(mname, body);
		return;
	}

	if (strcmp(dir, "include") == 0) {
		char end_ch = 0;
		int is_sys = 0;
		if (*p == '<') {
			end_ch = '>';
			is_sys = 1;
			p++;
		} else if (*p == '"') {
			end_ch = '"';
			p++;
		} else {
			cc_error("expected <...> or \"...\" after #include");
		}
		char hname[128];
		int hl = 0;
		while (*p != '\0' && *p != '\n' && *p != end_ch && hl < 127) {
			hname[hl++] = *p++;
		}
		hname[hl] = '\0';
		if (*p == end_ch) {
			p++;
		}
		while (*p != '\0' && *p != '\n') {
			p++;
		}
		if (*p == '\n') {
			p++;
			src_stack[src_top].line++;
		}
		src_stack[src_top].p = p;

		if (is_sys && is_builtin_header(hname)) {
			return;
		}

		/* Try opening relative to main source dir, CWD, or /include/ */
		char cand[256];
		char *hbuf = NULL;
		if (hname[0] == '/') {
			hbuf = read_entire_file(hname);
		} else {
			if (main_src_dir[0]) {
				strcpy(cand, main_src_dir);
				int cl = strlen(cand);
				if (cl > 0 && cand[cl - 1] != '/') {
					cand[cl++] = '/';
				}
				strcpy(cand + cl, hname);
				hbuf = read_entire_file(cand);
			}
			if (!hbuf) {
				hbuf = read_entire_file(hname);
			}
			if (!hbuf) {
				strcpy(cand, "/include/");
				strcpy(cand + 9, hname);
				hbuf = read_entire_file(cand);
			}
		}
		if (!hbuf) {
			if (is_builtin_header(hname)) {
				return;
			}
			cc_error_str("cannot open #include file", hname);
		}
		push_source(hbuf, hbuf, hname, 1, -1);
		return;
	}

	/* Ignore other preprocessor lines (#pragma, etc.) */
	while (*p != '\0' && *p != '\n') {
		p++;
	}
	if (*p == '\n') {
		p++;
		src_stack[src_top].line++;
	}
	src_stack[src_top].p = p;
}

static void next_tok(void) {
	for (;;) {
		if (src_top < 0) {
			tok = TK_EOF;
			return;
		}
		const char *p = src_stack[src_top].p;

		while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
			if (*p == '\n') {
				src_stack[src_top].line++;
			}
			p++;
		}
		src_stack[src_top].p = p;

		if (*p == '\0') {
			pop_source();
			continue;
		}

		/* Line comment */
		if (p[0] == '/' && p[1] == '/') {
			p += 2;
			while (*p != '\0' && *p != '\n') {
				p++;
			}
			src_stack[src_top].p = p;
			continue;
		}

		/* Block comment */
		if (p[0] == '/' && p[1] == '*') {
			p += 2;
			while (*p != '\0' && !(p[0] == '*' && p[1] == '/')) {
				if (*p == '\n') {
					src_stack[src_top].line++;
				}
				p++;
			}
			if (*p != '\0') {
				p += 2;
			}
			src_stack[src_top].p = p;
			continue;
		}

		/* Preprocessor directive */
		if (*p == '#') {
			src_stack[src_top].p = p + 1;
			handle_preprocessor();
			continue;
		}

		/* Identifier or Keyword */
		if (is_alpha(*p)) {
			int l = 0;
			while (is_alnum(*p)) {
				if (l < MAX_IDENT - 1) {
					tok_ident[l++] = *p;
				}
				p++;
			}
			tok_ident[l] = '\0';
			src_stack[src_top].p = p;

			int midx = find_macro(tok_ident);
			if (midx >= 0 && !macro_is_active(midx)) {
				push_source(macros[midx].body, NULL,
					    src_stack[src_top].filename,
					    src_stack[src_top].line, midx);
				continue;
			}

			if (strcmp(tok_ident, "void") == 0)      { tok = TK_VOID; return; }
			if (strcmp(tok_ident, "char") == 0)      { tok = TK_CHAR; return; }
			if (strcmp(tok_ident, "int") == 0)       { tok = TK_INT; return; }
			if (strcmp(tok_ident, "unsigned") == 0)  { tok = TK_UNSIGNED; return; }
			if (strcmp(tok_ident, "long") == 0)      { tok = TK_LONG; return; }
			if (strcmp(tok_ident, "size_t") == 0)    { tok = TK_INT; return; }
			if (strcmp(tok_ident, "const") == 0)     { tok = TK_CONST; return; }
			if (strcmp(tok_ident, "static") == 0)    { tok = TK_STATIC; return; }
			if (strcmp(tok_ident, "inline") == 0)    { tok = TK_STATIC; return; }
			if (strcmp(tok_ident, "enum") == 0)      { tok = TK_ENUM; return; }
			if (strcmp(tok_ident, "struct") == 0)    { tok = TK_STRUCT; return; }
			if (strcmp(tok_ident, "if") == 0)        { tok = TK_IF; return; }
			if (strcmp(tok_ident, "else") == 0)      { tok = TK_ELSE; return; }
			if (strcmp(tok_ident, "while") == 0)     { tok = TK_WHILE; return; }
			if (strcmp(tok_ident, "for") == 0)       { tok = TK_FOR; return; }
			if (strcmp(tok_ident, "do") == 0)        { tok = TK_DO; return; }
			if (strcmp(tok_ident, "return") == 0)    { tok = TK_RETURN; return; }
			if (strcmp(tok_ident, "break") == 0)     { tok = TK_BREAK; return; }
			if (strcmp(tok_ident, "continue") == 0)  { tok = TK_CONTINUE; return; }
			if (strcmp(tok_ident, "sizeof") == 0)    { tok = TK_SIZEOF; return; }

			tok = TK_IDENT;
			return;
		}

		/* Numeric literal */
		if (*p >= '0' && *p <= '9') {
			uint32_t v = 0;
			if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
				p += 2;
				while ((*p >= '0' && *p <= '9') ||
				       (*p >= 'a' && *p <= 'f') ||
				       (*p >= 'A' && *p <= 'F')) {
					int d = (*p <= '9') ? (*p - '0')
					      : (*p <= 'F') ? (*p - 'A' + 10)
							    : (*p - 'a' + 10);
					v = (v << 4) + (uint32_t)d;
					p++;
				}
			} else if (p[0] == '0') {
				while (*p >= '0' && *p <= '7') {
					v = (v << 3) + (uint32_t)(*p - '0');
					p++;
				}
			} else {
				while (*p >= '0' && *p <= '9') {
					v = v * 10U + (uint32_t)(*p - '0');
					p++;
				}
			}
			while (*p == 'u' || *p == 'U' || *p == 'l' || *p == 'L') {
				p++;
			}
			src_stack[src_top].p = p;
			tok_num = (int32_t)v;
			tok = TK_NUM;
			return;
		}

		/* Character literal */
		if (*p == '\'') {
			p++;
			char ch;
			if (*p == '\\') {
				p++;
				ch = parse_escape(&p);
			} else {
				ch = *p++;
			}
			if (*p != '\'') {
				cc_error("unterminated character literal");
			}
			p++;
			src_stack[src_top].p = p;
			tok_num = (int32_t)(u_char)ch;
			tok = TK_NUM;
			return;
		}

		/* String literal (supports adjacent C string concatenation) */
		if (*p == '"') {
			tok_str_len = 0;
			for (;;) {
				p++; /* skip opening '"' */
				while (*p != '\0' && *p != '"') {
					if (*p == '\n') {
						cc_error("unterminated string literal");
					}
					char ch;
					if (*p == '\\') {
						p++;
						ch = parse_escape(&p);
					} else {
						ch = *p++;
					}
					if (tok_str_len < (int)sizeof(tok_str) - 1) {
						tok_str[tok_str_len++] = ch;
					}
				}
				if (*p != '"') {
					cc_error("unterminated string literal");
				}
				p++;
				src_stack[src_top].p = p;
				/* Check if immediately followed by another '"' */
				const char *q = p;
				int extra_lines = 0;
				while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') {
					if (*q == '\n') extra_lines++;
					q++;
				}
				if (*q == '"') {
					src_stack[src_top].line += extra_lines;
					p = q;
					continue;
				}
				break;
			}
			tok_str[tok_str_len] = '\0';
			tok = TK_STR;
			return;
		}

		/* Multi-character operators */
		if (p[0] == '.' && p[1] == '.' && p[2] == '.') { src_stack[src_top].p = p + 3; tok = TK_ELLIPSIS; return; }
		if (p[0] == '<' && p[1] == '<' && p[2] == '=') { src_stack[src_top].p = p + 3; tok = TK_SHLEQ; return; }
		if (p[0] == '>' && p[1] == '>' && p[2] == '=') { src_stack[src_top].p = p + 3; tok = TK_SHREQ; return; }
		if (p[0] == '=' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_EQ; return; }
		if (p[0] == '!' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_NE; return; }
		if (p[0] == '<' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_LE; return; }
		if (p[0] == '>' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_GE; return; }
		if (p[0] == '<' && p[1] == '<') { src_stack[src_top].p = p + 2; tok = TK_SHL; return; }
		if (p[0] == '>' && p[1] == '>') { src_stack[src_top].p = p + 2; tok = TK_SHR; return; }
		if (p[0] == '&' && p[1] == '&') { src_stack[src_top].p = p + 2; tok = TK_AND; return; }
		if (p[0] == '|' && p[1] == '|') { src_stack[src_top].p = p + 2; tok = TK_OR; return; }
		if (p[0] == '+' && p[1] == '+') { src_stack[src_top].p = p + 2; tok = TK_INC; return; }
		if (p[0] == '-' && p[1] == '-') { src_stack[src_top].p = p + 2; tok = TK_DEC; return; }
		if (p[0] == '-' && p[1] == '>') { src_stack[src_top].p = p + 2; tok = TK_ARROW; return; }
		if (p[0] == '+' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_ADDEQ; return; }
		if (p[0] == '-' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_SUBEQ; return; }
		if (p[0] == '*' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_MULEQ; return; }
		if (p[0] == '/' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_DIVEQ; return; }
		if (p[0] == '%' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_MODEQ; return; }
		if (p[0] == '&' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_ANDEQ; return; }
		if (p[0] == '|' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_OREQ; return; }
		if (p[0] == '^' && p[1] == '=') { src_stack[src_top].p = p + 2; tok = TK_XOREQ; return; }

		/* Single-character token */
		tok = (u_char)*p;
		src_stack[src_top].p = p + 1;
		return;
	}
}

static void expect(int t) {
	if (tok != t) {
		char msg[64];
		strcpy(msg, "unexpected token");
		cc_error(msg);
	}
	next_tok();
}

/* ---------------- Type & Symbol Table Helpers ---------------- */

static int type_size(int ty) {
	if (ty >= TY_PTR) {
		return 4;
	}
	if (ty == TY_CHAR) {
		return 1;
	}
	if (ty >= TY_STRUCT_BASE) {
		return structs[ty - TY_STRUCT_BASE].size;
	}
	return 4;
}

static int deref_stride(int ptr_ty) {
	int elem = ptr_ty - TY_PTR;
	if (elem == TY_VOID) {
		return 1;
	}
	return type_size(elem);
}

static int is_type_start(int t) {
	return t == TK_VOID || t == TK_CHAR || t == TK_INT ||
	       t == TK_UNSIGNED || t == TK_LONG || t == TK_CONST ||
	       t == TK_STATIC || t == TK_ENUM || t == TK_STRUCT;
}

static int find_gsym(const char *name) {
	for (int i = ngsyms - 1; i >= 0; i--) {
		if (strcmp(gsyms[i].name, name) == 0) {
			return i;
		}
	}
	return -1;
}

static int find_lsym(const char *name) {
	for (int i = nlsyms - 1; i >= 0; i--) {
		if (strcmp(lsyms[i].name, name) == 0) {
			return i;
		}
	}
	return -1;
}

static int add_gsym(const char *name, int kind, int ty) {
	if (ngsyms >= MAX_GSYMS) {
		cc_error("global symbol table overflow");
	}
	struct Sym *s = &gsyms[ngsyms];
	memset(s, 0, sizeof(*s));
	strcpy(s->name, name);
	s->kind = kind;
	s->ty = ty;
	return ngsyms++;
}

static int find_or_add_struct(const char *name) {
	for (int i = 0; i < nstructs; i++) {
		if (strcmp(structs[i].name, name) == 0) {
			return i;
		}
	}
	if (nstructs >= MAX_STRUCTS) {
		cc_error("too many struct definitions");
	}
	memset(&structs[nstructs], 0, sizeof(struct StructDef));
	strcpy(structs[nstructs].name, name);
	return nstructs++;
}

static int append_data_bytes(const void *buf, int len, int align) {
	while ((cc_data_len & (align - 1)) != 0) {
		if (cc_data_len >= CC_MAX_DATA) cc_error("data buffer overflow");
		cc_data[cc_data_len++] = 0;
	}
	if (cc_data_len + len > CC_MAX_DATA) {
		cc_error("data buffer overflow");
	}
	int off = cc_data_len;
	if (buf) {
		memcpy(cc_data + off, buf, (size_t)len);
	} else {
		memset(cc_data + off, 0, (size_t)len);
	}
	cc_data_len += len;
	return off;
}

static int alloc_bss_bytes(int len, int align) {
	cc_bss_len = (cc_bss_len + align - 1) & ~(align - 1);
	int off = cc_bss_len;
	cc_bss_len += len;
	return off;
}

/* Forward declarations for expression parser */
static struct ExprVal parse_expr(void);
static struct ExprVal parse_assign(void);
static struct ExprVal parse_unary(void);
static int32_t parse_const_expr(void);

static void parse_enum_spec(void) {
	expect(TK_ENUM);
	if (tok == TK_IDENT) {
		next_tok();
	}
	if (tok != '{') {
		return;
	}
	next_tok();
	int32_t val = 0;
	while (tok != '}' && tok != TK_EOF) {
		if (tok != TK_IDENT) {
			cc_error("expected identifier in enum");
		}
		char ename[MAX_IDENT];
		strcpy(ename, tok_ident);
		next_tok();
		if (tok == '=') {
			next_tok();
			val = parse_const_expr();
		}
		int idx = add_gsym(ename, SYM_ENUM, TY_INT);
		gsyms[idx].val = val++;
		if (tok == ',') {
			next_tok();
		} else {
			break;
		}
	}
	expect('}');
}

static int parse_base_type(void);

static int parse_struct_spec(void) {
	expect(TK_STRUCT);
	char sname[MAX_IDENT];
	if (tok == TK_IDENT) {
		strcpy(sname, tok_ident);
		next_tok();
	} else {
		/* Anonymous struct */
		strcpy(sname, "__anon_");
		sname[7] = (char)('0' + (nstructs % 10));
		sname[8] = '\0';
	}
	int sid = find_or_add_struct(sname);
	if (tok != '{') {
		return TY_STRUCT_BASE + sid;
	}
	next_tok();
	structs[sid].first_field = nsfields;
	int off = 0;
	int count = 0;
	while (tok != '}' && tok != TK_EOF) {
		int bty = parse_base_type();
		for (;;) {
			int fty = bty;
			while (tok == '*') {
				fty += TY_PTR;
				next_tok();
			}
			if (tok != TK_IDENT) {
				cc_error("expected struct field name");
			}
			if (nsfields >= MAX_FIELDS) {
				cc_error("too many struct fields");
			}
			struct StructField *f = &sfields[nsfields++];
			strcpy(f->name, tok_ident);
			next_tok();
			f->ty = fty;
			f->is_array = 0;
			f->array_len = 1;
			if (tok == '[') {
				next_tok();
				f->is_array = 1;
				f->array_len = parse_const_expr();
				expect(']');
			}
			int elem_sz = type_size(fty);
			int align = (elem_sz >= 4) ? 4 : 1;
			off = (off + align - 1) & ~(align - 1);
			f->offset = off;
			off += elem_sz * f->array_len;
			count++;
			if (tok == ',') {
				next_tok();
			} else {
				break;
			}
		}
		expect(';');
	}
	expect('}');
	structs[sid].nfields = count;
	structs[sid].size = (off + 3) & ~3;
	structs[sid].defined = 1;
	return TY_STRUCT_BASE + sid;
}

static int parse_base_type(void) {
	int saw_unsigned = 0;
	int base = -1;
	while (is_type_start(tok)) {
		if (tok == TK_CONST || tok == TK_STATIC) {
			next_tok();
		} else if (tok == TK_UNSIGNED) {
			saw_unsigned = 1;
			next_tok();
		} else if (tok == TK_LONG) {
			if (base < 0) base = TY_INT;
			next_tok();
		} else if (tok == TK_VOID) {
			base = TY_VOID;
			next_tok();
		} else if (tok == TK_CHAR) {
			base = TY_CHAR;
			next_tok();
		} else if (tok == TK_INT) {
			base = TY_INT;
			next_tok();
		} else if (tok == TK_ENUM) {
			parse_enum_spec();
			base = TY_INT;
		} else if (tok == TK_STRUCT) {
			base = parse_struct_spec();
		}
	}
	if (base < 0 && saw_unsigned) {
		base = TY_INT;
	}
	if (base < 0) {
		cc_error("expected type specifier");
	}
	return base;
}

static int parse_type_name(void) {
	int ty = parse_base_type();
	while (tok == '*') {
		ty += TY_PTR;
		next_tok();
	}
	return ty;
}

/* ---------------- Expression Code Generator ---------------- */

static void to_rval(struct ExprVal *v) {
	if (!v->is_lval) {
		return;
	}
	if (v->is_array) {
		v->ty += TY_PTR;
		v->is_lval = 0;
		v->is_array = 0;
		return;
	}
	if (v->ty >= TY_STRUCT_BASE && v->ty < TY_PTR) {
		/* Struct address kept in a0 */
		v->is_lval = 0;
		return;
	}
	if (v->ty == TY_CHAR) {
		emit_lbu(RV_A0, RV_A0, 0);
	} else {
		emit_lw(RV_A0, RV_A0, 0);
	}
	v->is_lval = 0;
}

static void emit_store_at_t0(int ty) {
	if (ty == TY_CHAR) {
		emit_andi(RV_A0, RV_A0, 0xFF);
		emit_sb(RV_A0, RV_T0, 0);
	} else {
		emit_sw(RV_A0, RV_T0, 0);
	}
}

static struct ExprVal parse_primary(void) {
	struct ExprVal v = {TY_INT, 0, 0};

	if (tok == TK_NUM) {
		emit_li(RV_A0, tok_num);
		next_tok();
		return v;
	}

	if (tok == TK_STR) {
		int off = append_data_bytes(tok_str, tok_str_len + 1, 1);
		emit_data_addr(off, 0);
		next_tok();
		v.ty = TY_CHAR + TY_PTR;
		return v;
	}

	if (tok == '(') {
		next_tok();
		v = parse_expr();
		expect(')');
		return v;
	}

	if (tok == TK_IDENT) {
		char name[MAX_IDENT];
		strcpy(name, tok_ident);
		next_tok();

		/* Function call? */
		if (tok == '(') {
			next_tok();
			int gidx = find_gsym(name);
			if (gidx < 0 || gsyms[gidx].kind != SYM_FUNC) {
				cc_error_str("call to undeclared function", name);
			}
			int nargs = 0;
			if (tok != ')') {
				for (;;) {
					if (nargs >= 8) {
						cc_error("more than 8 function arguments unsupported");
					}
					struct ExprVal av = parse_assign();
					to_rval(&av);
					emit_push(RV_A0);
					nargs++;
					if (tok == ',') {
						next_tok();
					} else {
						break;
					}
				}
			}
			expect(')');
			/* Pop evaluated args from stack into a0..a_{nargs-1} in reverse order */
			for (int i = nargs - 1; i >= 0; i--) {
				emit_pop(RV_A0 + (u_int)i);
			}
			emit_call_sym(gidx);
			v.ty = gsyms[gidx].ty;
			v.is_lval = 0;
			v.is_array = 0;
			return v;
		}

		/* Local variable? */
		int lidx = find_lsym(name);
		if (lidx >= 0) {
			struct Sym *s = &lsyms[lidx];
			emit_fp_addr(RV_A0, s->val);
			if (s->is_array) {
				v.ty = s->ty + TY_PTR;
				v.is_lval = 0;
				v.is_array = 1;
			} else {
				v.ty = s->ty;
				v.is_lval = 1;
			}
			return v;
		}

		/* Global variable or enum constant? */
		int gidx = find_gsym(name);
		if (gidx < 0) {
			cc_error_str("undeclared identifier", name);
		}
		struct Sym *s = &gsyms[gidx];
		if (s->kind == SYM_ENUM) {
			emit_li(RV_A0, s->val);
			v.ty = TY_INT;
			return v;
		}
		if (s->kind == SYM_GVAR) {
			emit_data_addr(s->val, s->is_bss);
			if (s->is_array) {
				v.ty = s->ty + TY_PTR;
				v.is_lval = 0;
				v.is_array = 1;
			} else {
				v.ty = s->ty;
				v.is_lval = 1;
			}
			return v;
		}
		cc_error_str("unexpected function identifier used as value", name);
	}

	cc_error("expected primary expression");
	return v;
}

static const struct StructField *lookup_struct_field(int struct_ty, const char *fname) {
	int sid = struct_ty - TY_STRUCT_BASE;
	if (sid < 0 || sid >= nstructs || !structs[sid].defined) {
		cc_error("member access on non-struct or incomplete struct");
	}
	int start = structs[sid].first_field;
	for (int i = 0; i < structs[sid].nfields; i++) {
		if (strcmp(sfields[start + i].name, fname) == 0) {
			return &sfields[start + i];
		}
	}
	cc_error_str("unknown struct field", fname);
	return NULL;
}

static struct ExprVal parse_postfix(void) {
	struct ExprVal v = parse_primary();
	for (;;) {
		if (tok == '[') {
			next_tok();
			to_rval(&v);
			if (v.ty < TY_PTR) {
				cc_error("subscripted value is not a pointer or array");
			}
			int stride = deref_stride(v.ty);
			emit_push(RV_A0);
			struct ExprVal idx = parse_expr();
			to_rval(&idx);
			if (stride == 4) {
				emit_slli(RV_A0, RV_A0, 2);
			} else if (stride > 1) {
				emit_li(RV_T1, stride);
				emit_mul(RV_A0, RV_A0, RV_T1);
			}
			emit_pop(RV_T0);
			emit_add(RV_A0, RV_T0, RV_A0);
			v.ty = v.ty - TY_PTR;
			v.is_lval = 1;
			v.is_array = 0;
			expect(']');
		} else if (tok == '.' || tok == TK_ARROW) {
			int is_arrow = (tok == TK_ARROW);
			next_tok();
			if (tok != TK_IDENT) {
				cc_error("expected field name after . or ->");
			}
			char fname[MAX_IDENT];
			strcpy(fname, tok_ident);
			next_tok();

			int sty;
			if (is_arrow) {
				to_rval(&v);
				if (v.ty < TY_PTR) {
					cc_error("'->' requires pointer to struct");
				}
				sty = v.ty - TY_PTR;
			} else {
				if (!v.is_lval && !(v.ty >= TY_STRUCT_BASE && v.ty < TY_PTR)) {
					cc_error("'.' requires struct lvalue");
				}
				sty = v.ty;
			}
			const struct StructField *f = lookup_struct_field(sty, fname);
			if (f->offset != 0) {
				if (f->offset >= -2048 && f->offset <= 2047) {
					emit_addi(RV_A0, RV_A0, f->offset);
				} else {
					emit_li(RV_T0, f->offset);
					emit_add(RV_A0, RV_A0, RV_T0);
				}
			}
			if (f->is_array) {
				v.ty = f->ty + TY_PTR;
				v.is_lval = 0;
				v.is_array = 1;
			} else {
				v.ty = f->ty;
				v.is_lval = 1;
				v.is_array = 0;
			}
		} else if (tok == TK_INC || tok == TK_DEC) {
			int is_inc = (tok == TK_INC);
			next_tok();
			if (!v.is_lval) {
				cc_error("postfix ++/-- requires lvalue");
			}
			int step = (v.ty >= TY_PTR) ? deref_stride(v.ty) : 1;
			if (!is_inc) {
				step = -step;
			}
			emit_mv(RV_T0, RV_A0);
			if (v.ty == TY_CHAR) {
				emit_lbu(RV_A0, RV_T0, 0);
				emit_addi(RV_T1, RV_A0, step);
				emit_sb(RV_T1, RV_T0, 0);
			} else {
				emit_lw(RV_A0, RV_T0, 0);
				emit_addi(RV_T1, RV_A0, step);
				emit_sw(RV_T1, RV_T0, 0);
			}
			v.is_lval = 0;
		} else {
			break;
		}
	}
	return v;
}

static struct ExprVal parse_unary(void) {
	if (tok == '+') {
		next_tok();
		struct ExprVal v = parse_unary();
		to_rval(&v);
		return v;
	}
	if (tok == '-') {
		next_tok();
		struct ExprVal v = parse_unary();
		to_rval(&v);
		emit_neg(RV_A0, RV_A0);
		v.ty = TY_INT;
		return v;
	}
	if (tok == '!') {
		next_tok();
		struct ExprVal v = parse_unary();
		to_rval(&v);
		emit_seqz(RV_A0, RV_A0);
		v.ty = TY_INT;
		return v;
	}
	if (tok == '~') {
		next_tok();
		struct ExprVal v = parse_unary();
		to_rval(&v);
		emit_not(RV_A0, RV_A0);
		v.ty = TY_INT;
		return v;
	}
	if (tok == '*') {
		next_tok();
		struct ExprVal v = parse_unary();
		to_rval(&v);
		if (v.ty < TY_PTR) {
			cc_error("dereferencing non-pointer");
		}
		v.ty -= TY_PTR;
		v.is_lval = 1;
		v.is_array = 0;
		return v;
	}
	if (tok == '&') {
		next_tok();
		struct ExprVal v = parse_unary();
		if (v.is_array) {
			/* a0 already holds base address, v.ty is already elem + TY_PTR */
			v.is_lval = 0;
			v.is_array = 0;
			return v;
		}
		if (!v.is_lval) {
			cc_error("cannot take address of rvalue");
		}
		v.ty += TY_PTR;
		v.is_lval = 0;
		return v;
	}
	if (tok == TK_INC || tok == TK_DEC) {
		int is_inc = (tok == TK_INC);
		next_tok();
		struct ExprVal v = parse_unary();
		if (!v.is_lval) {
			cc_error("prefix ++/-- requires lvalue");
		}
		int step = (v.ty >= TY_PTR) ? deref_stride(v.ty) : 1;
		if (!is_inc) {
			step = -step;
		}
		emit_mv(RV_T0, RV_A0);
		if (v.ty == TY_CHAR) {
			emit_lbu(RV_A0, RV_T0, 0);
			emit_addi(RV_A0, RV_A0, step);
			emit_andi(RV_A0, RV_A0, 0xFF);
			emit_sb(RV_A0, RV_T0, 0);
		} else {
			emit_lw(RV_A0, RV_T0, 0);
			emit_addi(RV_A0, RV_A0, step);
			emit_sw(RV_A0, RV_T0, 0);
		}
		v.is_lval = 0;
		return v;
	}
	if (tok == TK_SIZEOF) {
		next_tok();
		int sz = 4;
		int saved_code = cc_code_len;
		int saved_data = cc_data_len;
		int saved_dr   = cc_dreloc_len;
		int saved_cr   = cc_creloc_len;

		if (tok == '(') {
			next_tok();
			if (is_type_start(tok)) {
				int ty = parse_type_name();
				sz = type_size(ty);
				expect(')');
			} else {
				struct ExprVal ev = parse_expr();
				expect(')');
				sz = type_size(ev.ty);
			}
		} else {
			struct ExprVal ev = parse_unary();
			sz = type_size(ev.ty);
		}
		/* Discard any speculative instructions emitted inside sizeof(expr) */
		cc_code_len   = saved_code;
		cc_data_len   = saved_data;
		cc_dreloc_len = saved_dr;
		cc_creloc_len = saved_cr;

		emit_li(RV_A0, sz);
		struct ExprVal rv = {TY_INT, 0, 0};
		return rv;
	}

	/* Type cast `(type)expr` vs parenthesized `(expr)` */
	if (tok == '(') {
		/* Peek ahead: save lexer cursor */
		struct SrcFrame saved_frame = src_stack[src_top];
		int saved_top = src_top;
		next_tok();
		if (is_type_start(tok)) {
			int cast_ty = parse_type_name();
			expect(')');
			struct ExprVal v = parse_unary();
			to_rval(&v);
			if (cast_ty == TY_CHAR) {
				emit_andi(RV_A0, RV_A0, 0xFF);
			}
			v.ty = cast_ty;
			v.is_lval = 0;
			v.is_array = 0;
			return v;
		}
		/* Restore lexer state to '(' and parse as primary `(expr)` */
		while (src_top > saved_top) {
			pop_source();
		}
		src_top = saved_top;
		src_stack[src_top] = saved_frame;
		tok = '(';
	}

	return parse_postfix();
}

static struct ExprVal parse_mul(void) {
	struct ExprVal v = parse_unary();
	while (tok == '*' || tok == '/' || tok == '%') {
		int op = tok;
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_unary();
		to_rval(&r);
		emit_pop(RV_T0);
		if (op == '*')      emit_mul(RV_A0, RV_T0, RV_A0);
		else if (op == '/') emit_div(RV_A0, RV_T0, RV_A0);
		else                emit_rem(RV_A0, RV_T0, RV_A0);
		v.ty = TY_INT;
	}
	return v;
}

static void emit_add_sub_values(int op, int lty, int rty, int *out_ty) {
	/* T0 = left, A0 = right */
	if (op == '+') {
		if (lty >= TY_PTR && rty < TY_PTR) {
			int st = deref_stride(lty);
			if (st == 4) emit_slli(RV_A0, RV_A0, 2);
			else if (st > 1) { emit_li(RV_T1, st); emit_mul(RV_A0, RV_A0, RV_T1); }
			emit_add(RV_A0, RV_T0, RV_A0);
			*out_ty = lty;
			return;
		}
		if (lty < TY_PTR && rty >= TY_PTR) {
			int st = deref_stride(rty);
			if (st == 4) emit_slli(RV_T0, RV_T0, 2);
			else if (st > 1) { emit_li(RV_T1, st); emit_mul(RV_T0, RV_T0, RV_T1); }
			emit_add(RV_A0, RV_T0, RV_A0);
			*out_ty = rty;
			return;
		}
		emit_add(RV_A0, RV_T0, RV_A0);
		*out_ty = TY_INT;
	} else {
		if (lty >= TY_PTR && rty < TY_PTR) {
			int st = deref_stride(lty);
			if (st == 4) emit_slli(RV_A0, RV_A0, 2);
			else if (st > 1) { emit_li(RV_T1, st); emit_mul(RV_A0, RV_A0, RV_T1); }
			emit_sub(RV_A0, RV_T0, RV_A0);
			*out_ty = lty;
			return;
		}
		if (lty >= TY_PTR && rty >= TY_PTR) {
			int st = deref_stride(lty);
			emit_sub(RV_A0, RV_T0, RV_A0);
			if (st == 4) emit_srai(RV_A0, RV_A0, 2);
			else if (st > 1) { emit_li(RV_T1, st); emit_div(RV_A0, RV_A0, RV_T1); }
			*out_ty = TY_INT;
			return;
		}
		emit_sub(RV_A0, RV_T0, RV_A0);
		*out_ty = TY_INT;
	}
}

static struct ExprVal parse_add(void) {
	struct ExprVal v = parse_mul();
	while (tok == '+' || tok == '-') {
		int op = tok;
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_mul();
		to_rval(&r);
		emit_pop(RV_T0);
		int res_ty = TY_INT;
		emit_add_sub_values(op, v.ty, r.ty, &res_ty);
		v.ty = res_ty;
	}
	return v;
}

static struct ExprVal parse_shift(void) {
	struct ExprVal v = parse_add();
	while (tok == TK_SHL || tok == TK_SHR) {
		int op = tok;
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_add();
		to_rval(&r);
		emit_pop(RV_T0);
		if (op == TK_SHL) emit_sll(RV_A0, RV_T0, RV_A0);
		else              emit_sra(RV_A0, RV_T0, RV_A0);
		v.ty = TY_INT;
	}
	return v;
}

static struct ExprVal parse_rel(void) {
	struct ExprVal v = parse_shift();
	while (tok == '<' || tok == '>' || tok == TK_LE || tok == TK_GE) {
		int op = tok;
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_shift();
		to_rval(&r);
		emit_pop(RV_T0);
		if (op == '<') {
			emit_slt(RV_A0, RV_T0, RV_A0);
		} else if (op == '>') {
			emit_slt(RV_A0, RV_A0, RV_T0);
		} else if (op == TK_LE) {
			emit_slt(RV_A0, RV_A0, RV_T0);
			emit_xori(RV_A0, RV_A0, 1);
		} else {
			emit_slt(RV_A0, RV_T0, RV_A0);
			emit_xori(RV_A0, RV_A0, 1);
		}
		v.ty = TY_INT;
	}
	return v;
}

static struct ExprVal parse_eq(void) {
	struct ExprVal v = parse_rel();
	while (tok == TK_EQ || tok == TK_NE) {
		int op = tok;
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_rel();
		to_rval(&r);
		emit_pop(RV_T0);
		emit_sub(RV_A0, RV_T0, RV_A0);
		if (op == TK_EQ) emit_seqz(RV_A0, RV_A0);
		else             emit_snez(RV_A0, RV_A0);
		v.ty = TY_INT;
	}
	return v;
}

static struct ExprVal parse_bitand(void) {
	struct ExprVal v = parse_eq();
	while (tok == '&') {
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_eq();
		to_rval(&r);
		emit_pop(RV_T0);
		emit_and(RV_A0, RV_T0, RV_A0);
		v.ty = TY_INT;
	}
	return v;
}

static struct ExprVal parse_bitxor(void) {
	struct ExprVal v = parse_bitand();
	while (tok == '^') {
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_bitand();
		to_rval(&r);
		emit_pop(RV_T0);
		emit_xor(RV_A0, RV_T0, RV_A0);
		v.ty = TY_INT;
	}
	return v;
}

static struct ExprVal parse_bitor(void) {
	struct ExprVal v = parse_bitxor();
	while (tok == '|') {
		next_tok();
		to_rval(&v);
		emit_push(RV_A0);
		struct ExprVal r = parse_bitxor();
		to_rval(&r);
		emit_pop(RV_T0);
		emit_or(RV_A0, RV_T0, RV_A0);
		v.ty = TY_INT;
	}
	return v;
}

static struct ExprVal parse_logand(void) {
	struct ExprVal v = parse_bitor();
	if (tok != TK_AND) {
		return v;
	}
	int patches[32];
	int np = 0;
	while (tok == TK_AND) {
		next_tok();
		to_rval(&v);
		patches[np++] = emit_jz();
		v = parse_bitor();
		to_rval(&v);
	}
	emit_snez(RV_A0, RV_A0);
	int end_pc = cc_code_len;
	for (int i = 0; i < np; i++) {
		patch_jmp(patches[i], end_pc);
	}
	v.ty = TY_INT;
	return v;
}

static struct ExprVal parse_logor(void) {
	struct ExprVal v = parse_logand();
	if (tok != TK_OR) {
		return v;
	}
	int patches[32];
	int np = 0;
	while (tok == TK_OR) {
		next_tok();
		to_rval(&v);
		patches[np++] = emit_jnz();
		v = parse_logand();
		to_rval(&v);
	}
	emit_snez(RV_A0, RV_A0);
	int skip_true = emit_jmp();
	int true_pc = cc_code_len;
	for (int i = 0; i < np; i++) {
		patch_jmp(patches[i], true_pc);
	}
	emit_li(RV_A0, 1);
	patch_jmp(skip_true, cc_code_len);
	v.ty = TY_INT;
	return v;
}

static struct ExprVal parse_ternary(void) {
	struct ExprVal v = parse_logor();
	if (tok != '?') {
		return v;
	}
	next_tok();
	to_rval(&v);
	int jfalse = emit_jz();
	struct ExprVal tv = parse_expr();
	to_rval(&tv);
	int jend = emit_jmp();
	expect(':');
	patch_jmp(jfalse, cc_code_len);
	struct ExprVal fv = parse_ternary();
	to_rval(&fv);
	patch_jmp(jend, cc_code_len);
	v.ty = (tv.ty >= TY_PTR) ? tv.ty : fv.ty;
	v.is_lval = 0;
	return v;
}

static int is_assign_op(int t) {
	return t == '=' || t == TK_ADDEQ || t == TK_SUBEQ || t == TK_MULEQ ||
	       t == TK_DIVEQ || t == TK_MODEQ || t == TK_ANDEQ || t == TK_OREQ ||
	       t == TK_XOREQ || t == TK_SHLEQ || t == TK_SHREQ;
}

static struct ExprVal parse_assign(void) {
	struct ExprVal v = parse_ternary();
	if (!is_assign_op(tok)) {
		return v;
	}
	if (!v.is_lval) {
		cc_error("left side of assignment is not an lvalue");
	}
	int op = tok;
	next_tok();

	if (op == '=') {
		emit_push(RV_A0);
		struct ExprVal r = parse_assign();
		to_rval(&r);
		emit_pop(RV_T0);
		emit_store_at_t0(v.ty);
		v.is_lval = 0;
		return v;
	}

	/* Compound assignment: save &lhs, load current value, evaluate rhs, compute, store */
	emit_push(RV_A0);
	if (v.ty == TY_CHAR) emit_lbu(RV_A0, RV_A0, 0);
	else                 emit_lw(RV_A0, RV_A0, 0);
	emit_push(RV_A0);

	struct ExprVal r = parse_assign();
	to_rval(&r);
	emit_pop(RV_T0); /* T0 = old lhs val, A0 = rhs val */

	int dummy_ty;
	if (op == TK_ADDEQ)      emit_add_sub_values('+', v.ty, r.ty, &dummy_ty);
	else if (op == TK_SUBEQ) emit_add_sub_values('-', v.ty, r.ty, &dummy_ty);
	else if (op == TK_MULEQ) emit_mul(RV_A0, RV_T0, RV_A0);
	else if (op == TK_DIVEQ) emit_div(RV_A0, RV_T0, RV_A0);
	else if (op == TK_MODEQ) emit_rem(RV_A0, RV_T0, RV_A0);
	else if (op == TK_ANDEQ) emit_and(RV_A0, RV_T0, RV_A0);
	else if (op == TK_OREQ)  emit_or(RV_A0, RV_T0, RV_A0);
	else if (op == TK_XOREQ) emit_xor(RV_A0, RV_T0, RV_A0);
	else if (op == TK_SHLEQ) emit_sll(RV_A0, RV_T0, RV_A0);
	else if (op == TK_SHREQ) emit_sra(RV_A0, RV_T0, RV_A0);

	emit_pop(RV_T0);
	emit_store_at_t0(v.ty);
	v.is_lval = 0;
	return v;
}

static struct ExprVal parse_expr(void) {
	struct ExprVal v = parse_assign();
	while (tok == ',') {
		next_tok();
		to_rval(&v);
		v = parse_assign();
	}
	return v;
}

/* Constant integer expression parser (for enum, array bounds, global initializers) */
static int32_t parse_const_add(void);

static int32_t parse_const_unary(void) {
	if (tok == '+') { next_tok(); return parse_const_unary(); }
	if (tok == '-') { next_tok(); return -parse_const_unary(); }
	if (tok == '~') { next_tok(); return ~parse_const_unary(); }
	if (tok == '!') { next_tok(); return !parse_const_unary(); }
	if (tok == '(') {
		next_tok();
		if (is_type_start(tok)) {
			parse_type_name();
			expect(')');
			return parse_const_unary();
		}
		int32_t v = parse_const_expr();
		expect(')');
		return v;
	}
	if (tok == TK_SIZEOF) {
		next_tok();
		expect('(');
		int ty = parse_type_name();
		expect(')');
		return type_size(ty);
	}
	if (tok == TK_NUM) {
		int32_t v = tok_num;
		next_tok();
		return v;
	}
	if (tok == TK_IDENT) {
		int gidx = find_gsym(tok_ident);
		if (gidx >= 0 && gsyms[gidx].kind == SYM_ENUM) {
			int32_t v = gsyms[gidx].val;
			next_tok();
			return v;
		}
		cc_error_str("non-constant identifier in constant expression", tok_ident);
	}
	cc_error("expected constant expression");
	return 0;
}

static int32_t parse_const_mul(void) {
	int32_t v = parse_const_unary();
	while (tok == '*' || tok == '/' || tok == '%') {
		int op = tok;
		next_tok();
		int32_t r = parse_const_unary();
		if (op == '*') v *= r;
		else if (op == '/') v = (r != 0) ? (v / r) : 0;
		else v = (r != 0) ? (v % r) : 0;
	}
	return v;
}

static int32_t parse_const_add(void) {
	int32_t v = parse_const_mul();
	while (tok == '+' || tok == '-' || tok == TK_SHL || tok == TK_SHR ||
	       tok == '&' || tok == '|' || tok == '^') {
		int op = tok;
		next_tok();
		int32_t r = parse_const_mul();
		if (op == '+') v += r;
		else if (op == '-') v -= r;
		else if (op == TK_SHL) v <<= (r & 31);
		else if (op == TK_SHR) v >>= (r & 31);
		else if (op == '&') v &= r;
		else if (op == '|') v |= r;
		else if (op == '^') v ^= r;
	}
	return v;
}

static int32_t parse_const_expr(void) {
	return parse_const_add();
}

/* ---------------- Statement & Function Code Generator ---------------- */

static int alloc_local_slot(const char *name, int ty, int is_array, int array_len) {
	if (nlsyms >= MAX_LSYMS) {
		cc_error("too many local variables");
	}
	int elem_sz = type_size(ty);
	int total_sz = elem_sz * (is_array ? array_len : 1);
	int align = (elem_sz >= 4 || is_array) ? 4 : 1;

	cur_local_off -= total_sz;
	if (align == 4) {
		cur_local_off &= ~3;
	}
	if (cur_local_off < min_local_off) {
		min_local_off = cur_local_off;
	}

	struct Sym *s = &lsyms[nlsyms];
	memset(s, 0, sizeof(*s));
	strcpy(s->name, name);
	s->kind = SYM_LVAR;
	s->ty = ty;
	s->is_array = is_array;
	s->array_len = array_len;
	s->val = cur_local_off;
	return nlsyms++;
}

static void parse_local_decl(int require_semi) {
	int base = parse_base_type();
	if (tok == ';') {
		/* standalone enum/struct definition inside function */
		if (require_semi) next_tok();
		return;
	}
	for (;;) {
		int ty = base;
		while (tok == '*') {
			ty += TY_PTR;
			next_tok();
		}
		if (tok != TK_IDENT) {
			cc_error("expected variable name in local declaration");
		}
		char vname[MAX_IDENT];
		strcpy(vname, tok_ident);
		next_tok();

		int is_arr = 0;
		int arr_len = 1;
		if (tok == '[') {
			next_tok();
			is_arr = 1;
			arr_len = parse_const_expr();
			if (arr_len <= 0) {
				cc_error("array size must be positive");
			}
			expect(']');
		}

		int lidx = alloc_local_slot(vname, ty, is_arr, arr_len);
		if (tok == '=') {
			next_tok();
			if (is_arr && ty == TY_CHAR && tok == TK_STR) {
				/* char buf[N] = "hello"; */
				for (int i = 0; i <= tok_str_len && i < arr_len; i++) {
					emit_fp_addr(RV_T0, lsyms[lidx].val + i);
					emit_li(RV_A0, (u_char)tok_str[i]);
					emit_sb(RV_A0, RV_T0, 0);
				}
				next_tok();
			} else if (is_arr && tok == '{') {
				next_tok();
				int i = 0;
				int esz = type_size(ty);
				while (tok != '}' && tok != TK_EOF) {
					emit_fp_addr(RV_A0, lsyms[lidx].val + i * esz);
					emit_push(RV_A0);
					struct ExprVal iv = parse_assign();
					to_rval(&iv);
					emit_pop(RV_T0);
					emit_store_at_t0(ty);
					i++;
					if (tok == ',') next_tok(); else break;
				}
				expect('}');
			} else {
				emit_fp_addr(RV_A0, lsyms[lidx].val);
				emit_push(RV_A0);
				struct ExprVal iv = parse_assign();
				to_rval(&iv);
				emit_pop(RV_T0);
				emit_store_at_t0(ty);
			}
		}

		if (tok == ',') {
			next_tok();
		} else {
			break;
		}
	}
	if (require_semi) {
		expect(';');
	}
}

static void parse_stmt(void);

static void parse_block(void) {
	expect('{');
	int saved_lsyms = nlsyms;
	int saved_off   = cur_local_off;

	while (tok != '}' && tok != TK_EOF) {
		if (is_type_start(tok)) {
			parse_local_decl(1);
		} else {
			parse_stmt();
		}
	}
	expect('}');

	nlsyms = saved_lsyms;
	cur_local_off = saved_off;
}

static void parse_stmt(void) {
	if (tok == '{') {
		parse_block();
		return;
	}
	if (tok == ';') {
		next_tok();
		return;
	}
	if (tok == TK_IF) {
		next_tok();
		expect('(');
		struct ExprVal cv = parse_expr();
		to_rval(&cv);
		expect(')');
		int jfalse = emit_jz();
		parse_stmt();
		if (tok == TK_ELSE) {
			next_tok();
			int jend = emit_jmp();
			patch_jmp(jfalse, cc_code_len);
			parse_stmt();
			patch_jmp(jend, cc_code_len);
		} else {
			patch_jmp(jfalse, cc_code_len);
		}
		return;
	}
	if (tok == TK_WHILE) {
		next_tok();
		if (loop_depth >= MAX_LOOPS) cc_error("loop nesting too deep");
		struct LoopCtx *lc = &loop_stack[loop_depth++];
		lc->has_cont_target = 1;
		lc->cont_target = cc_code_len;
		lc->ncont = 0;
		lc->nbreak = 0;

		expect('(');
		struct ExprVal cv = parse_expr();
		to_rval(&cv);
		expect(')');
		lc->break_patches[lc->nbreak++] = emit_jz();

		parse_stmt();
		int jback = emit_jmp();
		patch_jmp(jback, lc->cont_target);

		int after = cc_code_len;
		for (int i = 0; i < lc->nbreak; i++) {
			patch_jmp(lc->break_patches[i], after);
		}
		loop_depth--;
		return;
	}
	if (tok == TK_DO) {
		next_tok();
		if (loop_depth >= MAX_LOOPS) cc_error("loop nesting too deep");
		struct LoopCtx *lc = &loop_stack[loop_depth++];
		lc->has_cont_target = 0;
		lc->ncont = 0;
		lc->nbreak = 0;

		int body_pc = cc_code_len;
		parse_stmt();

		int cond_pc = cc_code_len;
		for (int i = 0; i < lc->ncont; i++) {
			patch_jmp(lc->cont_patches[i], cond_pc);
		}

		expect(TK_WHILE);
		expect('(');
		struct ExprVal cv = parse_expr();
		to_rval(&cv);
		expect(')');
		expect(';');

		int jagain = emit_jnz();
		patch_jmp(jagain, body_pc);

		int after = cc_code_len;
		for (int i = 0; i < lc->nbreak; i++) {
			patch_jmp(lc->break_patches[i], after);
		}
		loop_depth--;
		return;
	}
	if (tok == TK_FOR) {
		next_tok();
		expect('(');
		int saved_lsyms = nlsyms;
		int saved_off   = cur_local_off;

		if (tok != ';') {
			if (is_type_start(tok)) {
				parse_local_decl(1);
			} else {
				struct ExprVal iv = parse_expr();
				to_rval(&iv);
				expect(';');
			}
		} else {
			next_tok();
		}

		if (loop_depth >= MAX_LOOPS) cc_error("loop nesting too deep");
		struct LoopCtx *lc = &loop_stack[loop_depth++];
		lc->has_cont_target = 0;
		lc->ncont = 0;
		lc->nbreak = 0;

		int cond_pc = cc_code_len;
		if (tok != ';') {
			struct ExprVal cv = parse_expr();
			to_rval(&cv);
			lc->break_patches[lc->nbreak++] = emit_jz();
		}
		expect(';');

		int j_to_body = emit_jmp();
		int step_pc = cc_code_len;
		lc->has_cont_target = 1;
		lc->cont_target = step_pc;

		if (tok != ')') {
			struct ExprVal sv = parse_expr();
			to_rval(&sv);
		}
		expect(')');
		int j_to_cond = emit_jmp();
		patch_jmp(j_to_cond, cond_pc);

		patch_jmp(j_to_body, cc_code_len);
		parse_stmt();

		int j_to_step = emit_jmp();
		patch_jmp(j_to_step, step_pc);

		int after = cc_code_len;
		for (int i = 0; i < lc->nbreak; i++) {
			patch_jmp(lc->break_patches[i], after);
		}
		loop_depth--;
		nlsyms = saved_lsyms;
		cur_local_off = saved_off;
		return;
	}
	if (tok == TK_BREAK) {
		next_tok();
		expect(';');
		if (loop_depth <= 0) cc_error("'break' outside loop");
		struct LoopCtx *lc = &loop_stack[loop_depth - 1];
		if (lc->nbreak >= MAX_PATCHES) cc_error("too many breaks in loop");
		lc->break_patches[lc->nbreak++] = emit_jmp();
		return;
	}
	if (tok == TK_CONTINUE) {
		next_tok();
		expect(';');
		if (loop_depth <= 0) cc_error("'continue' outside loop");
		struct LoopCtx *lc = &loop_stack[loop_depth - 1];
		int j = emit_jmp();
		if (lc->has_cont_target) {
			patch_jmp(j, lc->cont_target);
		} else {
			if (lc->ncont >= MAX_PATCHES) cc_error("too many continues in loop");
			lc->cont_patches[lc->ncont++] = j;
		}
		return;
	}
	if (tok == TK_RETURN) {
		next_tok();
		if (tok != ';') {
			struct ExprVal rv = parse_expr();
			to_rval(&rv);
		} else {
			emit_li(RV_A0, 0);
		}
		expect(';');
		if (nepilogue_patches >= MAX_PATCHES) cc_error("too many return statements");
		epilogue_patches[nepilogue_patches++] = emit_jmp();
		return;
	}

	struct ExprVal ev = parse_expr();
	to_rval(&ev);
	expect(';');
}

/* ---------------- Top-Level Declarations & Functions ---------------- */

static void parse_top_level(void) {
	int base = parse_base_type();
	if (tok == ';') {
		/* Standalone enum or struct declaration */
		next_tok();
		return;
	}

	for (;;) {
		int ty = base;
		while (tok == '*') {
			ty += TY_PTR;
			next_tok();
		}
		if (tok != TK_IDENT) {
			cc_error("expected identifier in top-level declaration");
		}
		char name[MAX_IDENT];
		strcpy(name, tok_ident);
		next_tok();

		/* Function declaration or definition? */
		if (tok == '(') {
			next_tok();
			int param_tys[8];
			char param_names[8][MAX_IDENT];
			int nparams = 0;
			int variadic = 0;

			if (tok != ')') {
				if (tok == TK_VOID) {
					/* Peek for `(void)` */
					struct SrcFrame sf = src_stack[src_top];
					int st = src_top;
					next_tok();
					if (tok == ')') {
						/* empty `(void)` */
					} else {
						while (src_top > st) pop_source();
						src_top = st;
						src_stack[src_top] = sf;
						tok = TK_VOID;
					}
				}
				while (tok != ')' && tok != TK_EOF) {
					if (tok == TK_ELLIPSIS) {
						variadic = 1;
						next_tok();
						break;
					}
					if (nparams >= 8) {
						cc_error("more than 8 parameters unsupported");
					}
					int pty = parse_type_name();
					param_names[nparams][0] = '\0';
					if (tok == TK_IDENT) {
						strcpy(param_names[nparams], tok_ident);
						next_tok();
					}
					if (tok == '[') {
						next_tok();
						if (tok != ']') parse_const_expr();
						expect(']');
						pty += TY_PTR;
					}
					param_tys[nparams++] = pty;
					if (tok == ',') {
						next_tok();
					} else {
						break;
					}
				}
			}
			expect(')');

			int gidx = find_gsym(name);
			if (gidx < 0) {
				gidx = add_gsym(name, SYM_FUNC, ty);
			} else if (gsyms[gidx].kind != SYM_FUNC) {
				cc_error_str("redeclared symbol as function", name);
			}
			struct Sym *fn = &gsyms[gidx];
			fn->ty = ty;
			fn->nparams = nparams;
			fn->is_variadic = variadic;
			for (int i = 0; i < nparams; i++) {
				fn->param_tys[i] = param_tys[i];
			}

			if (tok == ';') {
				next_tok();
				return;
			}

			if (fn->defined) {
				cc_error_str("redefinition of function", name);
			}
			fn->defined = 1;
			fn->val = cc_code_len;

			/* Reset per-function codegen state */
			nlsyms = 0;
			cur_func_ret_ty = ty;
			cur_local_off = -40;
			min_local_off = -40;
			nepilogue_patches = 0;
			loop_depth = 0;

			/*
			 * Frame layout (s0 == old_sp):
			 *   s0 -  4 : saved ra
			 *   s0 -  8 : saved old s0
			 *   s0 - 40 + i*4 : spilled a_i (ascending so &param0 + k works for variadics!)
			 *   s0 - 44 ..    : local variables
			 */
			int patch_fsz = emit_li_fixed2(RV_T0, -48);
			emit_mv(RV_T1, RV_S0);
			emit_mv(RV_S0, RV_SP);
			emit_add(RV_SP, RV_SP, RV_T0);
			emit_sw(RV_RA, RV_S0, -4);
			emit_sw(RV_T1, RV_S0, -8);

			int spill_cnt = variadic ? 8 : nparams;
			for (int i = 0; i < spill_cnt; i++) {
				int off = -40 + i * 4;
				emit_sw(RV_A0 + (u_int)i, RV_S0, off);
			}
			for (int i = 0; i < nparams; i++) {
				if (param_names[i][0] != '\0') {
					struct Sym *ps = &lsyms[nlsyms++];
					memset(ps, 0, sizeof(*ps));
					strcpy(ps->name, param_names[i]);
					ps->kind = SYM_LVAR;
					ps->ty = param_tys[i];
					ps->val = -40 + i * 4;
				}
			}

			parse_block();

			/* Default fall-through return 0 */
			emit_li(RV_A0, 0);

			int epilogue_pc = cc_code_len;
			for (int i = 0; i < nepilogue_patches; i++) {
				patch_jmp(epilogue_patches[i], epilogue_pc);
			}

			emit_lw(RV_RA, RV_S0, -4);
			emit_lw(RV_T1, RV_S0, -8);
			emit_mv(RV_SP, RV_S0);
			emit_mv(RV_S0, RV_T1);
			emit_ret();

			int frame_sz = ((-min_local_off) + 15) & ~15;
			if (frame_sz < 48) {
				frame_sz = 48;
			}
			patch_li_fixed2(patch_fsz, RV_T0, -frame_sz);
			nlsyms = 0;
			return;
		}

		/* Global variable (scalar or 1D array) */
		int is_arr = 0;
		int arr_len = 1;
		int unsized_arr = 0;
		if (tok == '[') {
			next_tok();
			is_arr = 1;
			if (tok == ']') {
				unsized_arr = 1;
				arr_len = 0;
			} else {
				arr_len = parse_const_expr();
			}
			expect(']');
		}

		int gidx = add_gsym(name, SYM_GVAR, ty);
		struct Sym *gv = &gsyms[gidx];
		gv->is_array = is_arr;

		int esz = type_size(ty);
		int align = (esz >= 4 || is_arr) ? 4 : 1;

		if (tok == '=') {
			next_tok();
			gv->is_bss = 0;
			if (is_arr && ty == TY_CHAR && tok == TK_STR) {
				int len = unsized_arr ? (tok_str_len + 1) : arr_len;
				int off = append_data_bytes(NULL, len, align);
				int cp = (tok_str_len < len) ? tok_str_len : len;
				memcpy(cc_data + off, tok_str, (size_t)cp);
				gv->array_len = len;
				gv->val = off;
				next_tok();
			} else if (is_arr && tok == '{') {
				next_tok();
				/* Align cc_data_len first */
				int off = append_data_bytes(NULL, 0, align);
				int cnt = 0;
				while (tok != '}' && tok != TK_EOF) {
					if (ty == (TY_CHAR + TY_PTR) && tok == TK_STR) {
						int soff = append_data_bytes(tok_str, tok_str_len + 1, 1);
						/* Wait: string interrupted contiguous array! Only support numeric array init directly, or pre-collect */
						(void)soff;
						cc_error("global string pointer array init unsupported; initialize in main");
					}
					int32_t iv = parse_const_expr();
					if (esz == 1) {
						u_char b = (u_char)iv;
						append_data_bytes(&b, 1, 1);
					} else {
						append_data_bytes(&iv, 4, 4);
					}
					cnt++;
					if (tok == ',') next_tok(); else break;
				}
				expect('}');
				if (!unsized_arr && cnt < arr_len) {
					append_data_bytes(NULL, (arr_len - cnt) * esz, 1);
					cnt = arr_len;
				}
				gv->array_len = cnt;
				gv->val = off;
			} else if (ty == (TY_CHAR + TY_PTR) && tok == TK_STR) {
				int soff = append_data_bytes(tok_str, tok_str_len + 1, 1);
				int32_t zero = 0;
				int poff = append_data_bytes(&zero, 4, 4);
				dprelocs[ndprelocs].at_data_off = poff;
				dprelocs[ndprelocs].target_off  = soff;
				dprelocs[ndprelocs].target_is_bss = 0;
				ndprelocs++;
				gv->val = poff;
				next_tok();
			} else {
				int32_t iv = parse_const_expr();
				if (esz == 1) {
					u_char b = (u_char)iv;
					gv->val = append_data_bytes(&b, 1, 1);
				} else {
					gv->val = append_data_bytes(&iv, 4, 4);
				}
				gv->array_len = 1;
			}
		} else {
			if (unsized_arr) {
				cc_error("array size missing in global declaration");
			}
			gv->is_bss = 1;
			gv->array_len = arr_len;
			gv->val = alloc_bss_bytes(esz * arr_len, align);
		}

		if (tok == ',') {
			next_tok();
		} else {
			break;
		}
	}
	expect(';');
}

/* ---------------- Bootstrap Entry Stubs & Relocation ---------------- */

static void emit_runtime_stubs(int *out_start_call_idx) {
	/*
	 * 0x00400000 <_start>:
	 *   lw   a0, 0(sp)      # argc
	 *   lw   a1, 4(sp)      # argv
	 *   jal  ra, __rt_entry # patched after prelude is compiled
	 *   ecall
	 */
	emit_lw(RV_A0, RV_SP, 0);
	emit_lw(RV_A1, RV_SP, 4);
	*out_start_call_idx = emit32(rv_j(0, RV_RA, 0x6F));
	emit_ecall();

	/*
	 * 0x00400010 <__syscall>:
	 *   ecall
	 *   ret
	 */
	int sc_sym = add_gsym("__syscall", SYM_FUNC, TY_INT);
	gsyms[sc_sym].defined = 1;
	gsyms[sc_sym].nparams = 6;
	gsyms[sc_sym].val = cc_code_len;
	emit_ecall();
	emit_ret();
}

static void extract_dir(const char *path, char *out_dir) {
	int last = -1;
	for (int i = 0; path[i] != '\0'; i++) {
		if (path[i] == '/') last = i;
	}
	if (last < 0) {
		out_dir[0] = '\0';
	} else if (last == 0) {
		strcpy(out_dir, "/");
	} else {
		memcpy(out_dir, path, (size_t)last);
		out_dir[last] = '\0';
	}
}

int main(int argc, char **argv) {
	const char *in_path = NULL;
	const char *out_path = "a.out";
	int verbose = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-o") == 0) {
			if (i + 1 >= argc) {
				printf("usage: cc [-v] [-o outfile] infile.c\n");
				return 1;
			}
			out_path = argv[++i];
		} else if (strcmp(argv[i], "-v") == 0) {
			verbose = 1;
		} else if (argv[i][0] == '-') {
			printf("usage: cc [-v] [-o outfile] infile.c\n");
			return 1;
		} else {
			in_path = argv[i];
		}
	}

	if (!in_path) {
		printf("usage: cc [-v] [-o outfile] infile.c\n");
		return 1;
	}

	/* Allocate compiler buffers on user heap */
	cc_code    = (uint32_t *)malloc(CC_MAX_CODE * sizeof(uint32_t));
	cc_data    = (u_char *)malloc(CC_MAX_DATA);
	cc_drelocs = (struct DataReloc *)malloc(CC_MAX_RELOC * sizeof(struct DataReloc));
	cc_crelocs = (struct CallReloc *)malloc(CC_MAX_RELOC * sizeof(struct CallReloc));
	if (!cc_code || !cc_data || !cc_drelocs || !cc_crelocs) {
		printf("cc: failed to allocate compiler buffers\n");
		return 1;
	}

	char *user_src = read_entire_file(in_path);
	if (!user_src) {
		printf("cc: cannot open input file '%s'\n", in_path);
		return 1;
	}

	extract_dir(in_path, main_src_dir);
	src_top = -1;

	/* Push user source first (bottom of stack), then runtime prelude on top (parsed first!) */
	push_source(user_src, user_src, in_path, 1, -1);
	push_source(cc_runtime_prelude, NULL, "<runtime>", 1, -1);

	int start_jal_idx = 0;
	emit_runtime_stubs(&start_jal_idx);

	next_tok();
	while (tok != TK_EOF) {
		parse_top_level();
	}

	/* Verify main() and __rt_entry() exist and patch _start -> __rt_entry */
	int main_sym = find_gsym("main");
	if (main_sym < 0 || !gsyms[main_sym].defined) {
		cc_error("undefined reference to 'main'");
	}
	int entry_sym = find_gsym("__rt_entry");
	if (entry_sym < 0 || !gsyms[entry_sym].defined) {
		cc_error("internal error: missing __rt_entry");
	}
	patch_jmp(start_jal_idx, gsyms[entry_sym].val);

	/* Resolve function call relocations */
	for (int i = 0; i < cc_creloc_len; i++) {
		int sidx = cc_crelocs[i].sym_idx;
		if (!gsyms[sidx].defined) {
			cc_error_str("undefined reference to function", gsyms[sidx].name);
		}
		patch_jmp(cc_crelocs[i].code_idx, gsyms[sidx].val);
	}

	/* Compute final segment virtual addresses and resolve data relocations */
	u_int text_bytes   = (u_int)cc_code_len * 4U;
	u_int text_aligned = ROUND(text_bytes, BY2PG);
	u_int data_vaddr   = CC_TEXT_VADDR + text_aligned;
	u_int bss_vaddr    = data_vaddr + ROUND((u_int)cc_data_len, 4);

	for (int i = 0; i < cc_dreloc_len; i++) {
		u_int base = cc_drelocs[i].is_bss ? bss_vaddr : data_vaddr;
		u_int target_va = base + (u_int)cc_drelocs[i].offset;
		patch_li_fixed2(cc_drelocs[i].code_idx, RV_A0, (int32_t)target_va);
	}

	for (int i = 0; i < ndprelocs; i++) {
		u_int base = dprelocs[i].target_is_bss ? bss_vaddr : data_vaddr;
		uint32_t target_va = base + (uint32_t)dprelocs[i].target_off;
		memcpy(cc_data + dprelocs[i].at_data_off, &target_va, 4);
	}

	int r = cc_write_elf(out_path, cc_code, cc_code_len, cc_data, cc_data_len, cc_bss_len);
	if (r < 0) {
		return 1;
	}

	if (verbose) {
		printf("[cc] '%s' -> '%s': .text=%u B (%d insns), .data=%d B, .bss=%d B\n",
		       in_path, out_path, text_bytes, cc_code_len, cc_data_len, cc_bss_len);
	}
	return 0;
}
