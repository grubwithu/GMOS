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
	int count = 4;
	ARGBEGIN {
	case 'c': {
		char *a = ARGF();
		if (!a) {
			printf("usage: ping [-c count] [ip]\n");
			return 1;
		}
		count = parse_int(a);
		if (count <= 0) count = 1;
		break;
	}
	default:
		printf("usage: ping [-c count] [ip]\n");
		return 1;
	}
	ARGEND

	const char *target_str = (argc >= 1) ? argv[0] : "10.0.2.2";
	uint32_t dst_be = 0;
	if (!inet_aton_be(target_str, &dst_be)) {
		printf("ping: invalid IPv4 address '%s'\n", target_str);
		return 1;
	}
	uint32_t dst_host = ntohl(dst_be);

	printf("PING %s (%s): 32 data bytes\n", target_str, target_str);

	uint16_t pid_id = (uint16_t)(env->env_id & 0xFFFFU);
	int sent = 0, recvd = 0;
	uint32_t min_us = 0xFFFFFFFFU, max_us = 0, sum_us = 0;

	for (int seq = 1; seq <= count; seq++) {
		sent++;
		uint32_t rtt_us = 0;
		uint8_t ttl = 0;
		int r = netipc_ping(dst_host, pid_id, (uint16_t)seq, 2000, &rtt_us, &ttl);
		if (r == 0) {
			recvd++;
			if (rtt_us < min_us) min_us = rtt_us;
			if (rtt_us > max_us) max_us = rtt_us;
			sum_us += rtt_us;
			printf("40 bytes from %s: icmp_seq=%d ttl=%u time=%u.%02u ms\n",
			       target_str, seq, ttl, rtt_us / 1000U, (rtt_us % 1000U) / 10U);
		} else {
			printf("Request timeout for icmp_seq %d (err=%d)\n", seq, r);
		}
	}

	int loss = ((sent - recvd) * 100) / sent;
	printf("--- %s ping statistics ---\n", target_str);
	printf("%d packets transmitted, %d packets received, %d%% packet loss\n",
	       sent, recvd, loss);
	if (recvd > 0) {
		uint32_t avg = sum_us / (uint32_t)recvd;
		printf("rtt min/avg/max = %u.%02u/%u.%02u/%u.%02u ms\n",
		       min_us / 1000U, (min_us % 1000U) / 10U,
		       avg / 1000U, (avg % 1000U) / 10U,
		       max_us / 1000U, (max_us % 1000U) / 10U);
	}
	return (recvd > 0) ? 0 : 1;
}
