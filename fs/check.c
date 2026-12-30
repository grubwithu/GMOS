#include "bcache.h"
#include "ext4.h"
#include "serv.h"
#include <lib.h>

static void fs_check(void) {
	u_int bno = 0;
	user_assert(ext4_alloc_block(&bno) == 0 && bno >= 2);
	ext4_free_block(bno);
	debugf("ext4 alloc_block/free_block is good\n");

	u_int ino = 0;
	struct ext4_inode node;
	user_assert(ext4_lookup_path("/not-found", &ino, &node) == -E_NOT_FOUND);
	user_assert(ext4_lookup_path("/newmotd", &ino, &node) == 0);
	debugf("ext4 lookup /newmotd (ino=%u, size=%u) is good\n", ino, node.i_size_lo);

	ext4_sync();
	debugf("ext4 fs_check passed!\n");
}

int main(void) {
	ext4_init();
	fs_check();
	return 0;
}
