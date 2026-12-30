#include <lib.h>

#define STREAM_BYTES 6000

static u_char tx_pattern(u_int idx) {
	return (u_char)((idx * 73U + (idx >> 6) * 19U + 0x5AU) & 0xFFU);
}

int main(void) {
	debugf("testnet: [1/5] checking VirtIO-Net interface & PktBuf pool...\n");
	struct NetIfInfo info0;
	user_assert(netipc_ifconfig(&info0) == 0);
	user_assert(info0.ip == MKIP(10, 0, 2, 15));
	u_int baseline_free = info0.pktbuf_free;
	user_assert(baseline_free == info0.pktbuf_total);

	if (info0.link_up) {
		debugf("testnet: [2/5] testing ARP + ICMP Echo to QEMU SLIRP gateway 10.0.2.2...\n");
		for (int seq = 1; seq <= 3; seq++) {
			uint32_t rtt_us = 0;
			uint8_t ttl = 0;
			int r = netipc_ping(MKIP(10, 0, 2, 2), 0xBEEF, (uint16_t)seq, 2000, &rtt_us, &ttl);
			user_assert(r == 0);
			debugf("  icmp_seq=%d reply from 10.0.2.2: ttl=%u rtt=%u us\n", seq, ttl, rtt_us);
		}
	}

	debugf("testnet: [3/5] testing UDP socket bind/sendto/recvfrom roundtrip...\n");
	int usrv = socket(AF_INET, SOCK_DGRAM, 0);
	user_assert(usrv >= 0);
	struct sockaddr_in uaddr;
	uaddr.sin_family = AF_INET;
	uaddr.sin_port   = htons(9999);
	uaddr.sin_addr   = htonl(INADDR_ANY);
	user_assert(bind(usrv, &uaddr) == 0);

	int upid = fork();
	user_assert(upid >= 0);
	if (upid == 0) {
		close(usrv);
		int ucli = socket(AF_INET, SOCK_DGRAM, 0);
		user_assert(ucli >= 0);
		struct sockaddr_in dst;
		dst.sin_family = AF_INET;
		dst.sin_port   = htons(9999);
		dst.sin_addr   = htonl(INADDR_LOOPBACK);
		const char *msg = "GMOS-UDP-PING";
		user_assert(sendto(ucli, msg, strlen(msg), 0, &dst) == (int)strlen(msg));
		char rbuf[64];
		struct sockaddr_in src;
		int n = recvfrom(ucli, rbuf, sizeof(rbuf) - 1, 0, &src);
		user_assert(n == 13);
		rbuf[n] = '\0';
		user_assert(strcmp(rbuf, "GMOS-UDP-PONG") == 0);
		user_assert(ntohs(src.sin_port) == 9999);
		close(ucli);
		return 0;
	}

	char ubuf[64];
	struct sockaddr_in upeer;
	int un = recvfrom(usrv, ubuf, sizeof(ubuf) - 1, 0, &upeer);
	user_assert(un == 13);
	ubuf[un] = '\0';
	user_assert(strcmp(ubuf, "GMOS-UDP-PING") == 0);
	const char *urep = "GMOS-UDP-PONG";
	user_assert(sendto(usrv, urep, strlen(urep), 0, &upeer) == (int)strlen(urep));
	close(usrv);

	int ust = -1;
	waitpid(upid, &ust);
	user_assert(ust == 0);

	debugf("testnet: [4/5] testing TCP 3-way handshake, 6000B multi-MSS stream & FIN EOF...\n");
	int lfd = socket(AF_INET, SOCK_STREAM, 0);
	user_assert(lfd >= 0);
	struct sockaddr_in taddr;
	taddr.sin_family = AF_INET;
	taddr.sin_port   = htons(8080);
	taddr.sin_addr   = htonl(INADDR_ANY);
	user_assert(bind(lfd, &taddr) == 0);
	user_assert(listen(lfd, 4) == 0);

	int tpid = fork();
	user_assert(tpid >= 0);
	if (tpid == 0) {
		close(lfd);
		int cfd = socket(AF_INET, SOCK_STREAM, 0);
		user_assert(cfd >= 0);
		struct sockaddr_in dst;
		dst.sin_family = AF_INET;
		dst.sin_port   = htons(8080);
		dst.sin_addr   = htonl(MKIP(10, 0, 2, 15));
		user_assert(connect(cfd, &dst) == 0);

		static u_char sbuf[STREAM_BYTES];
		for (u_int i = 0; i < STREAM_BYTES; i++) {
			sbuf[i] = tx_pattern(i);
		}
		user_assert(write(cfd, sbuf, STREAM_BYTES) == STREAM_BYTES);

		char ack[16];
		int an = read(cfd, ack, sizeof(ack) - 1);
		user_assert(an == 2 && ack[0] == 'O' && ack[1] == 'K');
		close(cfd);
		return 0;
	}

	struct sockaddr_in tpeer;
	int afd = accept(lfd, &tpeer);
	user_assert(afd >= 0);
	static u_char rstream[STREAM_BYTES];
	u_int got = 0;
	while (got < STREAM_BYTES) {
		int n = read(afd, rstream + got, STREAM_BYTES - got);
		user_assert(n > 0);
		got += (u_int)n;
	}
	for (u_int i = 0; i < STREAM_BYTES; i++) {
		if (rstream[i] != tx_pattern(i)) {
			user_panic("TCP stream mismatch at byte %u", i);
		}
	}
	user_assert(write(afd, "OK", 2) == 2);
	/* Verify clean FIN EOF after client closes */
	char eof_ch;
	user_assert(read(afd, &eof_ch, 1) == 0);
	close(afd);
	close(lfd);

	int tst = -1;
	waitpid(tpid, &tst);
	user_assert(tst == 0);

	debugf("testnet: [5/5] verifying zero PktBuf leaks...\n");
	struct NetIfInfo info1;
	user_assert(netipc_ifconfig(&info1) == 0);
	debugf("  PktBuf pool after tests: %u / %u free (RX=%u TX=%u)\n",
	       info1.pktbuf_free, info1.pktbuf_total, info1.rx_pkts, info1.tx_pkts);
	user_assert(info1.pktbuf_free == baseline_free);

	debugf("testnet passed!\n");
	return 0;
}
