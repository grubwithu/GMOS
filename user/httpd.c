#include <lib.h>

static int parse_int(const char *s) {
	int v = 0;
	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (*s - '0');
		s++;
	}
	return v;
}

static int uint_to_dec(u_int v, char *out) {
	char tmp[16];
	int n = 0;
	if (v == 0) {
		tmp[n++] = '0';
	} else {
		while (v > 0) {
			tmp[n++] = (char)('0' + (v % 10));
			v /= 10;
		}
	}
	int k = 0;
	while (n > 0) {
		out[k++] = tmp[--n];
	}
	out[k] = '\0';
	return k;
}

static void send_str(int fd, const char *s) {
	int l = strlen(s);
	if (l > 0) {
		write(fd, s, (u_int)l);
	}
}

static void handle_http_client(int cfd) {
	static char req[1024];
	int n = read(cfd, req, sizeof(req) - 1);
	if (n <= 0) {
		return;
	}
	req[n] = '\0';

	/* Parse "GET /path HTTP/1.x" */
	if (!(req[0] == 'G' && req[1] == 'E' && req[2] == 'T' && req[3] == ' ')) {
		send_str(cfd, "HTTP/1.0 405 Method Not Allowed\r\nConnection: close\r\n\r\nMethod Not Allowed\n");
		return;
	}

	char path[256];
	int pi = 0;
	const char *p = req + 4;
	while (*p == ' ') p++;
	while (*p && *p != ' ' && *p != '\r' && *p != '\n' && *p != '?' && pi < 254) {
		path[pi++] = *p++;
	}
	path[pi] = '\0';

	if (strcmp(path, "/") == 0) {
		strcpy(path, "/motd");
	}

	struct Stat st;
	if (stat(path, &st) < 0) {
		send_str(cfd, "HTTP/1.0 404 Not Found\r\nServer: GMOS-httpd/1.0\r\nConnection: close\r\n\r\n404 Not Found\n");
		return;
	}

	if (st.st_isdir) {
		int dfd = open(path, O_RDONLY);
		if (dfd < 0) {
			send_str(cfd, "HTTP/1.0 500 Internal Error\r\nConnection: close\r\n\r\n");
			return;
		}
		send_str(cfd, "HTTP/1.0 200 OK\r\nServer: GMOS-httpd/1.0\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\n");
		struct File f;
		while (readn(dfd, &f, sizeof(f)) == sizeof(f)) {
			if (f.f_name[0]) {
				send_str(cfd, f.f_name);
				if (f.f_type == FTYPE_DIR) send_str(cfd, "/");
				send_str(cfd, "\n");
			}
		}
		close(dfd);
		return;
	}

	int ffd = open(path, O_RDONLY);
	if (ffd < 0) {
		send_str(cfd, "HTTP/1.0 404 Not Found\r\nConnection: close\r\n\r\n404 Not Found\n");
		return;
	}

	char hdr[256];
	char clen[16];
	uint_to_dec(st.st_size, clen);
	int hl = 0;
	const char *h1 = "HTTP/1.0 200 OK\r\nServer: GMOS-httpd/1.0\r\nContent-Type: text/plain\r\nContent-Length: ";
	const char *h2 = "\r\nConnection: close\r\n\r\n";
	strcpy(hdr + hl, h1); hl += strlen(h1);
	strcpy(hdr + hl, clen); hl += strlen(clen);
	strcpy(hdr + hl, h2); hl += strlen(h2);
	write(cfd, hdr, (u_int)hl);

	static char fbuf[2048];
	int r;
	while ((r = read(ffd, fbuf, sizeof(fbuf))) > 0) {
		write(cfd, fbuf, (u_int)r);
	}
	close(ffd);
}

int main(int argc, char **argv) {
	int port = 80;
	int max_reqs = 0; /* 0 = serve indefinitely */

	ARGBEGIN {
	case 'p': {
		char *a = ARGF();
		if (a) port = parse_int(a);
		break;
	}
	case 'n': {
		char *a = ARGF();
		if (a) max_reqs = parse_int(a);
		break;
	}
	default:
		printf("usage: httpd [-p port] [-n max_reqs]\n");
		return 1;
	}
	ARGEND

	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	if (lfd < 0) {
		printf("httpd: socket failed: %d\n", lfd);
		return 1;
	}

	struct sockaddr_in addr;
	addr.sin_family = AF_INET;
	addr.sin_port   = htons((uint16_t)port);
	addr.sin_addr   = htonl(INADDR_ANY);

	if (bind(lfd, &addr) < 0 || listen(lfd, 8) < 0) {
		printf("httpd: bind/listen on port %d failed\n", port);
		close(lfd);
		return 1;
	}

	printf("[httpd] listening on 0.0.0.0:%d\n", port);

	int served = 0;
	for (;;) {
		struct sockaddr_in peer;
		int cfd = accept(lfd, &peer);
		if (cfd < 0) {
			continue;
		}
		handle_http_client(cfd);
		close(cfd);
		served++;
		if (max_reqs > 0 && served >= max_reqs) {
			break;
		}
	}

	close(lfd);
	return 0;
}
