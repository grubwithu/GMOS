#include <lib.h>

static int parse_int(const char *s) {
	int v = 0;
	while (*s >= '0' && *s <= '9') {
		v = v * 10 + (*s - '0');
		s++;
	}
	return v;
}

int main(int argc, char **argv) {
	int show_headers = 0;
	ARGBEGIN {
	case 'i':
		show_headers = 1;
		break;
	default:
		printf("usage: httpget [-i] <ip> <port> <path>\n");
		return 1;
	}
	ARGEND

	if (argc < 2 || argc > 3) {
		printf("usage: httpget [-i] <ip> <port> [path]\n");
		return 1;
	}

	const char *ip_str   = argv[0];
	int port             = parse_int(argv[1]);
	const char *url_path = (argc == 3) ? argv[2] : "/";

	uint32_t ip_be = 0;
	if (!inet_aton_be(ip_str, &ip_be) || port <= 0 || port > 65535) {
		printf("httpget: invalid target %s:%s\n", ip_str, argv[1]);
		return 1;
	}

	int s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		printf("httpget: socket failed: %d\n", s);
		return 1;
	}

	struct sockaddr_in srv;
	srv.sin_family = AF_INET;
	srv.sin_port   = htons((uint16_t)port);
	srv.sin_addr   = ip_be;

	int r = connect(s, &srv);
	if (r < 0) {
		printf("httpget: connect to %s:%d failed: %d\n", ip_str, port, r);
		close(s);
		return 1;
	}

	/* Send HTTP/1.0 GET request via standard write() on devsock */
	char req[512];
	int rl = 0;
	const char *p1 = "GET ";
	const char *p2 = " HTTP/1.0\r\nHost: ";
	const char *p3 = "\r\nUser-Agent: GMOS-httpget/1.0\r\nConnection: close\r\n\r\n";
	strcpy(req + rl, p1); rl += strlen(p1);
	strcpy(req + rl, url_path); rl += strlen(url_path);
	strcpy(req + rl, p2); rl += strlen(p2);
	strcpy(req + rl, ip_str); rl += strlen(ip_str);
	strcpy(req + rl, p3); rl += strlen(p3);

	if (write(s, req, (u_int)rl) != rl) {
		printf("httpget: failed to send HTTP request\n");
		close(s);
		return 1;
	}

	static char rxbuf[4096];
	static char hdrbuf[2048];
	int hdr_len = 0;
	int body_started = show_headers ? 1 : 0;

	for (;;) {
		int n = read(s, rxbuf, sizeof(rxbuf));
		if (n <= 0) {
			break;
		}
		if (body_started) {
			write(1, rxbuf, (u_int)n);
			continue;
		}
		for (int i = 0; i < n; i++) {
			if (hdr_len < (int)sizeof(hdrbuf) - 1) {
				hdrbuf[hdr_len++] = rxbuf[i];
			}
			if ((hdr_len >= 4 &&
			     hdrbuf[hdr_len - 4] == '\r' && hdrbuf[hdr_len - 3] == '\n' &&
			     hdrbuf[hdr_len - 2] == '\r' && hdrbuf[hdr_len - 1] == '\n') ||
			    (hdr_len >= 2 &&
			     hdrbuf[hdr_len - 2] == '\n' && hdrbuf[hdr_len - 1] == '\n')) {
				body_started = 1;
				int rem = n - (i + 1);
				if (rem > 0) {
					write(1, rxbuf + i + 1, (u_int)rem);
				}
				break;
			}
		}
	}

	close(s);
	return 0;
}
