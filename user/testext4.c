#include <lib.h>

#define BIG_SIZE (80 * 1024)       // 80 KiB contiguous/large file test (20 blocks)
#define FRAG_BLKS 10               // 10 interleaved 4KB blocks -> forces >4 extents -> depth 0->1 split!

static u_char blkbuf[4096];
static u_char rdbuf[4096];

static u_char pattern_byte(u_int tag, u_int offset) {
	return (u_char)((tag * 131U + (offset >> 8) * 17U + offset) & 0xFFU);
}

static void fill_block(u_char *buf, u_int tag, u_int base_off) {
	for (u_int i = 0; i < 4096; i++) {
		buf[i] = pattern_byte(tag, base_off + i);
	}
}

static void verify_range(int fd, u_int tag, u_int total_bytes) {
	seek(fd, 0);
	u_int off = 0;
	while (off < total_bytes) {
		u_int want = total_bytes - off;
		if (want > sizeof(rdbuf)) {
			want = sizeof(rdbuf);
		}
		int n = readn(fd, rdbuf, want);
		user_assert(n == (int)want);
		for (u_int i = 0; i < want; i++) {
			u_char exp = pattern_byte(tag, off + i);
			if (rdbuf[i] != exp) {
				user_panic("mismatch tag=%u at off=%u: got 0x%02x expected 0x%02x",
					   tag, off + i, rdbuf[i], exp);
			}
		}
		off += want;
	}
}

int main(void) {
	debugf("testext4: [1/4] testing 80 KiB large file write/read...\n");
	int fd = open("/ext4_big.bin", O_RDWR | O_CREAT | O_TRUNC);
	user_assert(fd >= 0);
	for (u_int off = 0; off < BIG_SIZE; off += 4096) {
		fill_block(blkbuf, 1, off);
		user_assert(write(fd, blkbuf, 4096) == 4096);
	}
	close(fd);

	fd = open("/ext4_big.bin", O_RDONLY);
	user_assert(fd >= 0);
	struct Stat st;
	user_assert(fstat(fd, &st) == 0 && st.st_size == BIG_SIZE && !st.st_isdir);
	verify_range(fd, 1, BIG_SIZE);
	close(fd);
	user_assert(remove("/ext4_big.bin") == 0);

	debugf("testext4: [2/4] testing interleaved multi-extent split (eh_depth 0 -> 1) & truncate...\n");
	int fda = open("/ext4_frag_a.bin", O_RDWR | O_CREAT | O_TRUNC);
	int fdb = open("/ext4_frag_b.bin", O_RDWR | O_CREAT | O_TRUNC);
	user_assert(fda >= 0 && fdb >= 0);

	// Interleave single-block allocations between A and B so neither can merge extents,
	// forcing 10 disjoint extents per file (exceeding 4 inline extents -> tree depth 1).
	for (u_int b = 0; b < FRAG_BLKS; b++) {
		fill_block(blkbuf, 10, b * 4096);
		user_assert(write(fda, blkbuf, 4096) == 4096);

		fill_block(blkbuf, 20, b * 4096);
		user_assert(write(fdb, blkbuf, 4096) == 4096);
	}
	close(fda);
	close(fdb);

	fda = open("/ext4_frag_a.bin", O_RDWR);
	fdb = open("/ext4_frag_b.bin", O_RDONLY);
	user_assert(fda >= 0 && fdb >= 0);
	verify_range(fda, 10, FRAG_BLKS * 4096);
	verify_range(fdb, 20, FRAG_BLKS * 4096);
	close(fdb);

	// Partial truncate across extent boundaries down to 18000 bytes (4 blocks + 1616 bytes)
	user_assert(ftruncate(fda, 18000) == 0);
	close(fda);

	fda = open("/ext4_frag_a.bin", O_RDONLY);
	user_assert(fda >= 0);
	user_assert(fstat(fda, &st) == 0 && st.st_size == 18000);
	verify_range(fda, 10, 18000);
	close(fda);

	user_assert(remove("/ext4_frag_b.bin") == 0);

	debugf("testext4: [3/4] testing nested mkdir, 24-file directory & cross-dir rename...\n");
	int d1 = open("/ext4_dir", O_WRONLY | O_CREAT | O_MKDIR);
	user_assert(d1 >= 0);
	close(d1);
	int d2 = open("/ext4_dir/sub1", O_WRONLY | O_CREAT | O_MKDIR);
	user_assert(d2 >= 0);
	close(d2);
	int d3 = open("/ext4_dir/sub1/deep", O_WRONLY | O_CREAT | O_MKDIR);
	user_assert(d3 >= 0);
	close(d3);

	for (int i = 0; i < 24; i++) {
		char p[64];
		// Build "/ext4_dir/sub1/f_XX.txt"
		int k = 0;
		const char *pfx = "/ext4_dir/sub1/f_";
		while (pfx[k]) {
			p[k] = pfx[k];
			k++;
		}
		p[k++] = '0' + (i / 10);
		p[k++] = '0' + (i % 10);
		p[k++] = '\0';
		int tf = open(p, O_RDWR | O_CREAT | O_TRUNC);
		user_assert(tf >= 0);
		user_assert(write(tf, p, strlen(p)) == (int)strlen(p));
		close(tf);
	}

	// Remove half of them to exercise ext4_dir_entry_2 rec_len coalescing
	for (int i = 0; i < 24; i += 2) {
		char p[64];
		int k = 0;
		const char *pfx = "/ext4_dir/sub1/f_";
		while (pfx[k]) {
			p[k] = pfx[k];
			k++;
		}
		p[k++] = '0' + (i / 10);
		p[k++] = '0' + (i % 10);
		p[k++] = '\0';
		user_assert(remove(p) == 0);
	}

	// Cross-directory move of an entire directory (updates '..' and parent link counts!)
	user_assert(rename("/ext4_dir/sub1", "/ext4_moved_sub") == 0);
	user_assert(stat("/ext4_dir/sub1", &st) == -E_NOT_FOUND);
	user_assert(stat("/ext4_moved_sub/deep", &st) == 0 && st.st_isdir);
	user_assert(stat("/ext4_moved_sub/f_01", &st) == 0 && !st.st_isdir);

	// Move fragmented file into moved directory as persistent artifact for post-QEMU e2fsck!
	user_assert(rename("/ext4_frag_a.bin", "/ext4_moved_sub/frag_a.bin") == 0);
	user_assert(remove("/ext4_dir") == 0); // now empty after sub1 moved out!

	debugf("testext4: [4/4] writing persistent verification file & syncing...\n");
	int pfd = open("/ext4_persist.txt", O_RDWR | O_CREAT | O_TRUNC);
	user_assert(pfd >= 0);
	const char *msg = "GMOS pure-C ext4 persistence verified!\n";
	user_assert(write(pfd, msg, strlen(msg)) == (int)strlen(msg));
	close(pfd);
	sync();

	debugf("testext4 passed!\n");
	return 0;
}
