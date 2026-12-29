#include <lib.h>

#define HIST_MAX 32
#define HIST_LEN 256

static char history[HIST_MAX][HIST_LEN];
static int hist_count = 0; // total entries added

void readline_add_history(const char *line) {
	if (line == NULL || line[0] == '\0') {
		return;
	}
	// Skip consecutive duplicate
	if (hist_count > 0 && strcmp(history[(hist_count - 1) % HIST_MAX], line) == 0) {
		return;
	}
	int slot = hist_count % HIST_MAX;
	int i = 0;
	while (line[i] != '\0' && i < HIST_LEN - 1) {
		history[slot][i] = line[i];
		i++;
	}
	history[slot][i] = '\0';
	hist_count++;
}

void readline_print_history(void) {
	int start = (hist_count > HIST_MAX) ? (hist_count - HIST_MAX) : 0;
	for (int i = start; i < hist_count; i++) {
		printf("%4d  %s\n", i + 1, history[i % HIST_MAX]);
	}
}

static void redraw_line(const char *prompt, const char *buf, int len, int pos) {
	printf("\r%s%s\x1b[K", prompt, buf);
	int back = len - pos;
	if (back > 0) {
		printf("\x1b[%dD", back);
	}
}

static int read_byte(char *ch) {
	return read(0, ch, 1);
}

int readline_edit(const char *prompt, char *buf, u_int max_len, rl_complete_fn completer) {
	if (max_len < 2) {
		return -1;
	}

	int len = 0;
	int pos = 0;
	buf[0] = '\0';

	int hist_min = (hist_count > HIST_MAX) ? (hist_count - HIST_MAX) : 0;
	int hist_cur = hist_count;
	char saved_line[HIST_LEN];
	saved_line[0] = '\0';

	cons_set_raw(1);
	printf("%s", prompt);

	for (;;) {
		char c;
		int r = read_byte(&c);
		if (r != 1) {
			cons_set_raw(0);
			return (r == 0 && len == 0) ? -1 : len;
		}

		// Enter
		if (c == '\r' || c == '\n') {
			buf[len] = '\0';
			printf("\n");
			cons_set_raw(0);
			return len;
		}

		// Ctrl-C: abort current line
		if (c == 0x03) {
			buf[0] = '\0';
			printf("^C\n");
			cons_set_raw(0);
			return 0;
		}

		// Ctrl-D: EOF if empty, else delete char at cursor
		if (c == 0x04) {
			if (len == 0) {
				printf("\n");
				cons_set_raw(0);
				return -1;
			}
			if (pos < len) {
				for (int i = pos; i < len; i++) {
					buf[i] = buf[i + 1];
				}
				len--;
				redraw_line(prompt, buf, len, pos);
			}
			continue;
		}

		// Ctrl-A: beginning of line
		if (c == 0x01) {
			if (pos > 0) {
				printf("\x1b[%dD", pos);
				pos = 0;
			}
			continue;
		}

		// Ctrl-E: end of line
		if (c == 0x05) {
			if (pos < len) {
				printf("\x1b[%dC", len - pos);
				pos = len;
			}
			continue;
		}

		// Ctrl-L: clear screen and redraw
		if (c == 0x0c) {
			printf("\x1b[2J\x1b[H");
			redraw_line(prompt, buf, len, pos);
			continue;
		}

		// Ctrl-U: kill from start to cursor
		if (c == 0x15) {
			if (pos > 0) {
				for (int i = 0; i <= len - pos; i++) {
					buf[i] = buf[pos + i];
				}
				len -= pos;
				pos = 0;
				redraw_line(prompt, buf, len, pos);
			}
			continue;
		}

		// Ctrl-K: kill from cursor to end
		if (c == 0x0b) {
			if (pos < len) {
				len = pos;
				buf[len] = '\0';
				redraw_line(prompt, buf, len, pos);
			}
			continue;
		}

		// Ctrl-W: delete previous word
		if (c == 0x17) {
			if (pos > 0) {
				int npos = pos;
				while (npos > 0 && buf[npos - 1] == ' ') {
					npos--;
				}
				while (npos > 0 && buf[npos - 1] != ' ') {
					npos--;
				}
				int diff = pos - npos;
				for (int i = npos; i <= len - diff; i++) {
					buf[i] = buf[i + diff];
				}
				len -= diff;
				pos = npos;
				redraw_line(prompt, buf, len, pos);
			}
			continue;
		}

		// Backspace (0x08 or 0x7f)
		if (c == '\b' || c == 0x7f) {
			if (pos > 0) {
				for (int i = pos - 1; i < len; i++) {
					buf[i] = buf[i + 1];
				}
				pos--;
				len--;
				if (pos == len) {
					printf("\b \b");
				} else {
					redraw_line(prompt, buf, len, pos);
				}
			}
			continue;
		}

		// Tab completion
		if (c == '\t' && completer != NULL) {
			char matches[32][128];
			int nmatch = completer(buf, pos, matches, 32);
			if (nmatch > 0) {
				// Find start of current word token before cursor
				int wstart = pos;
				while (wstart > 0 && buf[wstart - 1] != ' ' &&
				       buf[wstart - 1] != '\t' && buf[wstart - 1] != '|' &&
				       buf[wstart - 1] != ';' && buf[wstart - 1] != '<' &&
				       buf[wstart - 1] != '>' && buf[wstart - 1] != '/') {
					wstart--;
				}
				int cur_wlen = pos - wstart;

				// Compute longest common prefix across all matches
				int lcp = strlen(matches[0]);
				for (int m = 1; m < nmatch; m++) {
					int k = 0;
					while (k < lcp && matches[m][k] == matches[0][k]) {
						k++;
					}
					lcp = k;
				}

				if (lcp > cur_wlen) {
					int add = lcp - cur_wlen;
					int add_space = (nmatch == 1 && matches[0][lcp - 1] != '/') ? 1 : 0;
					if ((u_int)(len + add + add_space + 1) < max_len) {
						for (int i = len; i >= pos; i--) {
							buf[i + add + add_space] = buf[i];
						}
						memcpy(buf + pos, matches[0] + cur_wlen, add);
						if (add_space) {
							buf[pos + add] = ' ';
						}
						len += add + add_space;
						pos += add + add_space;
						redraw_line(prompt, buf, len, pos);
					}
				} else if (nmatch == 1) {
					int add_space = (matches[0][lcp - 1] != '/') ? 1 : 0;
					if (add_space && (u_int)(len + 2) < max_len) {
						for (int i = len; i >= pos; i--) {
							buf[i + 1] = buf[i];
						}
						buf[pos] = ' ';
						len++;
						pos++;
						redraw_line(prompt, buf, len, pos);
					}
				} else {
					printf("\n");
					for (int m = 0; m < nmatch; m++) {
						printf("%s  ", matches[m]);
					}
					printf("\n");
					redraw_line(prompt, buf, len, pos);
				}
			}
			continue;
		}

		// ANSI Escape sequence: ESC [ ...
		if (c == 0x1b) {
			char seq1, seq2;
			if (read_byte(&seq1) != 1) {
				continue;
			}
			if (seq1 == '[' || seq1 == 'O') {
				if (read_byte(&seq2) != 1) {
					continue;
				}
				if (seq2 == 'A') { // Up arrow: older history
					if (hist_cur > hist_min) {
						if (hist_cur == hist_count) {
							int sl = (len < HIST_LEN - 1) ? len : (HIST_LEN - 1);
							memcpy(saved_line, buf, sl);
							saved_line[sl] = '\0';
						}
						hist_cur--;
						const char *h = history[hist_cur % HIST_MAX];
						int hl = strlen(h);
						if ((u_int)hl >= max_len) {
							hl = max_len - 1;
						}
						memcpy(buf, h, hl);
						buf[hl] = '\0';
						len = hl;
						pos = hl;
						redraw_line(prompt, buf, len, pos);
					}
				} else if (seq2 == 'B') { // Down arrow: newer history
					if (hist_cur < hist_count) {
						hist_cur++;
						const char *src = (hist_cur == hist_count)
								      ? saved_line
								      : history[hist_cur % HIST_MAX];
						int hl = strlen(src);
						if ((u_int)hl >= max_len) {
							hl = max_len - 1;
						}
						memcpy(buf, src, hl);
						buf[hl] = '\0';
						len = hl;
						pos = hl;
						redraw_line(prompt, buf, len, pos);
					}
				} else if (seq2 == 'C') { // Right arrow
					if (pos < len) {
						printf("\x1b[C");
						pos++;
					}
				} else if (seq2 == 'D') { // Left arrow
					if (pos > 0) {
						printf("\x1b[D");
						pos--;
					}
				} else if (seq2 == 'H') { // Home
					if (pos > 0) {
						printf("\x1b[%dD", pos);
						pos = 0;
					}
				} else if (seq2 == 'F') { // End
					if (pos < len) {
						printf("\x1b[%dC", len - pos);
						pos = len;
					}
				} else if (seq2 >= '1' && seq2 <= '9') {
					char seq3;
					if (read_byte(&seq3) == 1 && seq3 == '~') {
						if (seq2 == '1' || seq2 == '7') { // Home
							if (pos > 0) {
								printf("\x1b[%dD", pos);
								pos = 0;
							}
						} else if (seq2 == '4' || seq2 == '8') { // End
							if (pos < len) {
								printf("\x1b[%dC", len - pos);
								pos = len;
							}
						} else if (seq2 == '3') { // Delete
							if (pos < len) {
								for (int i = pos; i < len; i++) {
									buf[i] = buf[i + 1];
								}
								len--;
								redraw_line(prompt, buf, len, pos);
							}
						}
					}
				}
			}
			continue;
		}

		// Printable character insertion
		if ((u_char)c >= 0x20 && (u_char)c < 0x7f) {
			if ((u_int)(len + 1) < max_len) {
				if (pos == len) {
					buf[len++] = c;
					buf[len] = '\0';
					pos++;
					printf("%c", c);
				} else {
					for (int i = len; i >= pos; i--) {
						buf[i + 1] = buf[i];
					}
					buf[pos] = c;
					len++;
					pos++;
					redraw_line(prompt, buf, len, pos);
				}
			}
		}
	}
}
