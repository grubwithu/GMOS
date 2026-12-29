#include "ext4.h"
#include "bcache.h"
#include "serv.h"

#define MAX_BG 32
#define EXT_LEAF_MAX ((BY2BLK - sizeof(struct ext4_extent_header)) / sizeof(struct ext4_extent))

static struct ext4_super_block sb;
static struct ext4_group_desc gds[MAX_BG];
static u_int ngroups;
static u_int gd_desc_size;

static inline u_int ext_len(uint16_t raw) {
	return (raw > 0x8000U) ? (raw - 0x8000U) : (u_int)raw;
}

static inline int ext_is_uninit(uint16_t raw) {
	return raw > 0x8000U;
}

static int bytes_eq(const void *a, const void *b, u_int n) {
	const u_char *pa = (const u_char *)a;
	const u_char *pb = (const u_char *)b;
	for (u_int i = 0; i < n; i++) {
		if (pa[i] != pb[i]) {
			return 0;
		}
	}
	return 1;
}

static void write_super(void) {
	struct Buf *b = bread(0);
	memcpy(b->data + EXT4_SUPER_OFFSET, &sb, sizeof(sb));
	bdirty(b);
	brelse(b);
}

static void write_gd(u_int g) {
	u_int off = g * gd_desc_size;
	u_int blk = (sb.s_first_data_block + 1) + (off / BY2BLK);
	u_int boff = off % BY2BLK;
	struct Buf *b = bread(blk);
	memcpy(b->data + boff, &gds[g], sizeof(struct ext4_group_desc));
	bdirty(b);
	brelse(b);
}

void ext4_init(void) {
	bcache_init();

	struct Buf *b = bread(0);
	memcpy(&sb, b->data + EXT4_SUPER_OFFSET, sizeof(sb));
	brelse(b);

	if (sb.s_magic != EXT4_SUPER_MAGIC) {
		user_panic("ext4_init: bad superblock magic 0x%04x (expected 0xEF53)", sb.s_magic);
	}
	u_int blk_sz = 1024U << sb.s_log_block_size;
	if (blk_sz != BY2BLK) {
		user_panic("ext4_init: unsupported block size %u (expected %u)", blk_sz, BY2BLK);
	}
	if (sb.s_inode_size < 128 || sb.s_inode_size > 256) {
		user_panic("ext4_init: unsupported inode size %u", sb.s_inode_size);
	}

	gd_desc_size = (sb.s_desc_size >= 32) ? sb.s_desc_size : 32;
	ngroups = (sb.s_blocks_count_lo - sb.s_first_data_block + sb.s_blocks_per_group - 1) /
		  sb.s_blocks_per_group;
	if (ngroups == 0 || ngroups > MAX_BG) {
		user_panic("ext4_init: invalid group count %u", ngroups);
	}

	for (u_int g = 0; g < ngroups; g++) {
		u_int off = g * gd_desc_size;
		u_int blk = (sb.s_first_data_block + 1) + (off / BY2BLK);
		u_int boff = off % BY2BLK;
		struct Buf *gb = bread(blk);
		memcpy(&gds[g], gb->data + boff, sizeof(struct ext4_group_desc));
		brelse(gb);
	}

	debugf("[ext4] mounted: %u blocks (%u free), %u inodes (%u free), %u group(s)\n",
	       sb.s_blocks_count_lo, sb.s_free_blocks_count_lo,
	       sb.s_inodes_count, sb.s_free_inodes_count, ngroups);
}

void ext4_sync(void) {
	bsync();
}

int ext4_alloc_block(u_int *out_bno) {
	for (u_int g = 0; g < ngroups; g++) {
		if (gds[g].bg_free_blocks_count_lo == 0) {
			continue;
		}
		u_int group_base = sb.s_first_data_block + g * sb.s_blocks_per_group;
		struct Buf *bm = bread(gds[g].bg_block_bitmap_lo);

		for (u_int bit = 0; bit < sb.s_blocks_per_group; bit++) {
			u_int bno = group_base + bit;
			if (bno >= sb.s_blocks_count_lo) {
				break;
			}
			if (bno < 2) {
				continue;
			}
			u_int byte_idx = bit >> 3;
			u_char mask = (u_char)(1U << (bit & 7));
			if ((bm->data[byte_idx] & mask) == 0) {
				bm->data[byte_idx] |= mask;
				bdirty(bm);
				brelse(bm);

				gds[g].bg_free_blocks_count_lo--;
				sb.s_free_blocks_count_lo--;
				write_gd(g);
				write_super();

				struct Buf *db = bread(bno);
				memset(db->data, 0, BY2BLK);
				bdirty(db);
				brelse(db);

				*out_bno = bno;
				return 0;
			}
		}
		brelse(bm);
	}
	return -E_NO_DISK;
}

void ext4_free_block(u_int bno) {
	if (bno < 2 || bno >= sb.s_blocks_count_lo) {
		return;
	}
	u_int rel = bno - sb.s_first_data_block;
	u_int g = rel / sb.s_blocks_per_group;
	u_int bit = rel % sb.s_blocks_per_group;
	if (g >= ngroups) {
		return;
	}

	struct Buf *bm = bread(gds[g].bg_block_bitmap_lo);
	u_int byte_idx = bit >> 3;
	u_char mask = (u_char)(1U << (bit & 7));
	if (bm->data[byte_idx] & mask) {
		bm->data[byte_idx] &= (u_char)~mask;
		bdirty(bm);
		brelse(bm);

		binvalidate(bno);

		gds[g].bg_free_blocks_count_lo++;
		sb.s_free_blocks_count_lo++;
		write_gd(g);
		write_super();
	} else {
		brelse(bm);
	}
}

int ext4_read_inode(u_int ino, struct ext4_inode *out) {
	if (ino == 0 || ino > sb.s_inodes_count) {
		return -E_INVAL;
	}
	u_int idx = ino - 1;
	u_int g = idx / sb.s_inodes_per_group;
	u_int local = idx % sb.s_inodes_per_group;
	u_int byte_off = local * sb.s_inode_size;
	u_int blk = gds[g].bg_inode_table_lo + (byte_off / BY2BLK);
	u_int boff = byte_off % BY2BLK;

	struct Buf *b = bread(blk);
	memset(out, 0, sizeof(*out));
	memcpy(out, b->data + boff, sb.s_inode_size);
	brelse(b);
	return 0;
}

int ext4_write_inode(u_int ino, const struct ext4_inode *in) {
	if (ino == 0 || ino > sb.s_inodes_count) {
		return -E_INVAL;
	}
	u_int idx = ino - 1;
	u_int g = idx / sb.s_inodes_per_group;
	u_int local = idx % sb.s_inodes_per_group;
	u_int byte_off = local * sb.s_inode_size;
	u_int blk = gds[g].bg_inode_table_lo + (byte_off / BY2BLK);
	u_int boff = byte_off % BY2BLK;

	struct Buf *b = bread(blk);
	memcpy(b->data + boff, in, sb.s_inode_size);
	bdirty(b);
	brelse(b);
	return 0;
}

static void init_extent_root(struct ext4_inode *in) {
	in->i_flags |= EXT4_EXTENTS_FL;
	memset(in->i_block, 0, sizeof(in->i_block));
	struct ext4_extent_header *eh = (struct ext4_extent_header *)in->i_block;
	eh->eh_magic = EXT4_EXT_MAGIC;
	eh->eh_entries = 0;
	eh->eh_max = 4;
	eh->eh_depth = 0;
	eh->eh_generation = 0;
}

static void ensure_extent_root(struct ext4_inode *in) {
	struct ext4_extent_header *eh = (struct ext4_extent_header *)in->i_block;
	if (eh->eh_magic != EXT4_EXT_MAGIC) {
		if (in->i_size_lo == 0 && in->i_blocks_lo == 0) {
			init_extent_root(in);
		} else {
			user_panic("ext4: non-extent inode encountered (magic=0x%04x, flags=0x%x)",
				   eh->eh_magic, in->i_flags);
		}
	}
}

int ext4_alloc_inode(int is_dir, u_int *out_ino) {
	u_int first_ino = sb.s_first_ino ? sb.s_first_ino : 11;
	for (u_int g = 0; g < ngroups; g++) {
		if (gds[g].bg_free_inodes_count_lo == 0) {
			continue;
		}
		struct Buf *bm = bread(gds[g].bg_inode_bitmap_lo);
		for (u_int bit = 0; bit < sb.s_inodes_per_group; bit++) {
			u_int ino = g * sb.s_inodes_per_group + bit + 1;
			if (ino > sb.s_inodes_count) {
				break;
			}
			if (ino < first_ino) {
				continue;
			}
			u_int byte_idx = bit >> 3;
			u_char mask = (u_char)(1U << (bit & 7));
			if ((bm->data[byte_idx] & mask) == 0) {
				bm->data[byte_idx] |= mask;
				bdirty(bm);
				brelse(bm);

				gds[g].bg_free_inodes_count_lo--;
				sb.s_free_inodes_count--;
				if (is_dir) {
					gds[g].bg_used_dirs_count_lo++;
				}
				write_gd(g);
				write_super();

				struct ext4_inode node;
				memset(&node, 0, sizeof(node));
				node.i_mode = is_dir ? (EXT4_S_IFDIR | 0755) : (EXT4_S_IFREG | 0644);
				node.i_links_count = is_dir ? 2 : 1;
				if (sb.s_inode_size > 128) {
					node.i_extra_isize = sb.s_want_extra_isize ? sb.s_want_extra_isize : 32;
				}
				init_extent_root(&node);
				ext4_write_inode(ino, &node);

				*out_ino = ino;
				return 0;
			}
		}
		brelse(bm);
	}
	return -E_NO_DISK;
}

void ext4_free_inode(u_int ino, int is_dir) {
	if (ino == 0 || ino > sb.s_inodes_count) {
		return;
	}
	struct ext4_inode zero_node;
	memset(&zero_node, 0, sizeof(zero_node));
	ext4_write_inode(ino, &zero_node);

	u_int idx = ino - 1;
	u_int g = idx / sb.s_inodes_per_group;
	u_int bit = idx % sb.s_inodes_per_group;
	if (g >= ngroups) {
		return;
	}

	struct Buf *bm = bread(gds[g].bg_inode_bitmap_lo);
	u_int byte_idx = bit >> 3;
	u_char mask = (u_char)(1U << (bit & 7));
	if (bm->data[byte_idx] & mask) {
		bm->data[byte_idx] &= (u_char)~mask;
		bdirty(bm);
		brelse(bm);

		gds[g].bg_free_inodes_count_lo++;
		sb.s_free_inodes_count++;
		if (is_dir && gds[g].bg_used_dirs_count_lo > 0) {
			gds[g].bg_used_dirs_count_lo--;
		}
		write_gd(g);
		write_super();
	} else {
		brelse(bm);
	}
}

/*
 * Try inserting or merging single block (lblock -> pblock) into a depth-0 extent leaf.
 * Returns 1 on success, 0 if leaf is full and cannot merge.
 */
static int leaf_try_insert(struct ext4_extent_header *leh, u_int lblock, u_int pblock) {
	struct ext4_extent *ext = (struct ext4_extent *)(leh + 1);
	u_int n = leh->eh_entries;
	u_int pos = 0;

	while (pos < n && ext[pos].ee_block < lblock) {
		pos++;
	}

	// Merge onto end of left neighbor extent if both logical & physical blocks are contiguous
	if (pos > 0) {
		struct ext4_extent *prev = &ext[pos - 1];
		u_int plen = ext_len(prev->ee_len);
		if (!ext_is_uninit(prev->ee_len) && plen < 32768U &&
		    prev->ee_block + plen == lblock &&
		    prev->ee_start_lo + plen == pblock) {
			prev->ee_len = (uint16_t)(plen + 1);
			return 1;
		}
	}

	// Merge onto front of right neighbor extent if contiguous
	if (pos < n) {
		struct ext4_extent *next = &ext[pos];
		u_int nlen = ext_len(next->ee_len);
		if (!ext_is_uninit(next->ee_len) && nlen < 32768U &&
		    lblock + 1 == next->ee_block &&
		    pblock + 1 == next->ee_start_lo) {
			next->ee_block = lblock;
			next->ee_start_lo = pblock;
			next->ee_len = (uint16_t)(nlen + 1);
			return 1;
		}
	}

	if (n >= leh->eh_max) {
		return 0;
	}

	for (u_int i = n; i > pos; i--) {
		ext[i] = ext[i - 1];
	}
	ext[pos].ee_block = lblock;
	ext[pos].ee_len = 1;
	ext[pos].ee_start_hi = 0;
	ext[pos].ee_start_lo = pblock;
	leh->eh_entries = (uint16_t)(n + 1);
	return 1;
}

static int leaf_lookup(struct ext4_extent_header *leh, u_int lblock, int create,
		       int *was_modified, u_int *out_pblock) {
	struct ext4_extent *ext = (struct ext4_extent *)(leh + 1);
	u_int n = leh->eh_entries;

	for (u_int i = 0; i < n; i++) {
		u_int eb = ext[i].ee_block;
		u_int elen = ext_len(ext[i].ee_len);
		if (lblock >= eb && lblock < eb + elen) {
			u_int pblk = ext[i].ee_start_lo + (lblock - eb);
			if (ext_is_uninit(ext[i].ee_len)) {
				if (!create) {
					*out_pblock = 0;
					return 0;
				}
				// Convert uninitialized extent of length 1 (or zero all blocks in extent)
				for (u_int k = 0; k < elen; k++) {
					struct Buf *zb = bread(ext[i].ee_start_lo + k);
					memset(zb->data, 0, BY2BLK);
					bdirty(zb);
					brelse(zb);
				}
				ext[i].ee_len = (uint16_t)elen;
				if (was_modified) {
					*was_modified = 1;
				}
			}
			*out_pblock = pblk;
			return 1;
		}
	}
	return 0;
}

int ext4_map_block(u_int ino, struct ext4_inode *inode, u_int lblock, int create, u_int *out_pblock) {
	ensure_extent_root(inode);
	struct ext4_extent_header *reh = (struct ext4_extent_header *)inode->i_block;

	// Fast lookup path supporting arbitrary depth >= 0
	if (reh->eh_depth == 0) {
		int mod = 0;
		if (leaf_lookup(reh, lblock, create, &mod, out_pblock)) {
			if (mod) {
				ext4_write_inode(ino, inode);
			}
			return 0;
		}
	} else {
		struct Buf *cur_buf = NULL;
		struct ext4_extent_header *ceh = reh;
		int not_found = 0;

		while (ceh->eh_depth > 0) {
			struct ext4_extent_idx *idx = (struct ext4_extent_idx *)(ceh + 1);
			u_int n = ceh->eh_entries;
			if (n == 0) {
				not_found = 1;
				break;
			}
			int chosen = -1;
			for (u_int i = 0; i < n; i++) {
				if (idx[i].ei_block <= lblock) {
					chosen = (int)i;
				} else {
					break;
				}
			}
			if (chosen < 0) {
				not_found = 1;
				break;
			}
			u_int next_blk = idx[chosen].ei_leaf_lo;
			if (cur_buf) {
				brelse(cur_buf);
			}
			cur_buf = bread(next_blk);
			ceh = (struct ext4_extent_header *)cur_buf->data;
			if (ceh->eh_magic != EXT4_EXT_MAGIC) {
				brelse(cur_buf);
				user_panic("ext4_map_block: bad extent node magic 0x%04x", ceh->eh_magic);
			}
		}

		if (!not_found) {
			int mod = 0;
			if (leaf_lookup(ceh, lblock, create, &mod, out_pblock)) {
				if (mod && cur_buf) {
					bdirty(cur_buf);
				}
				if (cur_buf) {
					brelse(cur_buf);
				}
				return 0;
			}
		}
		if (cur_buf) {
			brelse(cur_buf);
		}
	}

	if (!create) {
		*out_pblock = 0;
		return 0;
	}

	// Allocate new physical data block
	u_int new_pblk;
	int r = ext4_alloc_block(&new_pblk);
	if (r < 0) {
		return r;
	}
	inode->i_blocks_lo += SECT2BLK;

	// Insert into depth 0 root
	if (reh->eh_depth == 0) {
		if (leaf_try_insert(reh, lblock, new_pblk)) {
			ext4_write_inode(ino, inode);
			*out_pblock = new_pblk;
			return 0;
		}

		// Root leaf (4 entries) is full -> promote root from depth 0 to depth 1!
		u_int leaf_bno;
		r = ext4_alloc_block(&leaf_bno);
		if (r < 0) {
			ext4_free_block(new_pblk);
			inode->i_blocks_lo -= SECT2BLK;
			return r;
		}
		inode->i_blocks_lo += SECT2BLK;

		struct Buf *lb = bread(leaf_bno);
		memset(lb->data, 0, BY2BLK);
		struct ext4_extent_header *leh = (struct ext4_extent_header *)lb->data;
		leh->eh_magic = EXT4_EXT_MAGIC;
		leh->eh_entries = reh->eh_entries;
		leh->eh_max = (uint16_t)EXT_LEAF_MAX;
		leh->eh_depth = 0;
		leh->eh_generation = 0;
		memcpy(leh + 1, reh + 1, reh->eh_entries * sizeof(struct ext4_extent));

		if (!leaf_try_insert(leh, lblock, new_pblk)) {
			brelse(lb);
			user_panic("ext4_map_block: promoted leaf insert failed");
		}
		struct ext4_extent *lext = (struct ext4_extent *)(leh + 1);
		u_int first_lblk = lext[0].ee_block;
		bdirty(lb);
		brelse(lb);

		memset(inode->i_block, 0, sizeof(inode->i_block));
		reh->eh_magic = EXT4_EXT_MAGIC;
		reh->eh_entries = 1;
		reh->eh_max = 4;
		reh->eh_depth = 1;
		reh->eh_generation = 0;
		struct ext4_extent_idx *ridx = (struct ext4_extent_idx *)(reh + 1);
		ridx[0].ei_block = first_lblk;
		ridx[0].ei_leaf_lo = leaf_bno;
		ridx[0].ei_leaf_hi = 0;
		ridx[0].ei_unused = 0;

		ext4_write_inode(ino, inode);
		*out_pblock = new_pblk;
		return 0;
	}

	// Insert into depth 1 extent tree (up to 4 x 340 = 1360 non-contiguous extents)
	if (reh->eh_depth == 1) {
		struct ext4_extent_idx *ridx = (struct ext4_extent_idx *)(reh + 1);
		u_int rn = reh->eh_entries;
		u_int k = 0;
		for (u_int i = 0; i < rn; i++) {
			if (ridx[i].ei_block <= lblock) {
				k = i;
			} else {
				break;
			}
		}

		struct Buf *lb = bread(ridx[k].ei_leaf_lo);
		struct ext4_extent_header *leh = (struct ext4_extent_header *)lb->data;
		if (leaf_try_insert(leh, lblock, new_pblk)) {
			struct ext4_extent *lext = (struct ext4_extent *)(leh + 1);
			ridx[k].ei_block = lext[0].ee_block;
			bdirty(lb);
			brelse(lb);
			ext4_write_inode(ino, inode);
			*out_pblock = new_pblk;
			return 0;
		}

		// Child leaf k (340 extents) is full -> split leaf k into two leaves!
		if (rn >= reh->eh_max) {
			brelse(lb);
			ext4_free_block(new_pblk);
			inode->i_blocks_lo -= SECT2BLK;
			return -E_NO_DISK;
		}

		u_int right_bno;
		r = ext4_alloc_block(&right_bno);
		if (r < 0) {
			brelse(lb);
			ext4_free_block(new_pblk);
			inode->i_blocks_lo -= SECT2BLK;
			return r;
		}
		inode->i_blocks_lo += SECT2BLK;

		struct Buf *rb = bread(right_bno);
		memset(rb->data, 0, BY2BLK);
		struct ext4_extent_header *right_eh = (struct ext4_extent_header *)rb->data;
		u_int total = leh->eh_entries;
		u_int left_cnt = total / 2;
		u_int right_cnt = total - left_cnt;

		struct ext4_extent *left_ext = (struct ext4_extent *)(leh + 1);
		struct ext4_extent *right_ext = (struct ext4_extent *)(right_eh + 1);

		right_eh->eh_magic = EXT4_EXT_MAGIC;
		right_eh->eh_entries = (uint16_t)right_cnt;
		right_eh->eh_max = (uint16_t)EXT_LEAF_MAX;
		right_eh->eh_depth = 0;
		right_eh->eh_generation = 0;
		memcpy(right_ext, left_ext + left_cnt, right_cnt * sizeof(struct ext4_extent));

		memset(left_ext + left_cnt, 0, right_cnt * sizeof(struct ext4_extent));
		leh->eh_entries = (uint16_t)left_cnt;

		if (lblock < right_ext[0].ee_block) {
			leaf_try_insert(leh, lblock, new_pblk);
		} else {
			leaf_try_insert(right_eh, lblock, new_pblk);
		}

		ridx[k].ei_block = left_ext[0].ee_block;
		for (u_int i = rn; i > k + 1; i--) {
			ridx[i] = ridx[i - 1];
		}
		ridx[k + 1].ei_block = right_ext[0].ee_block;
		ridx[k + 1].ei_leaf_lo = right_bno;
		ridx[k + 1].ei_leaf_hi = 0;
		ridx[k + 1].ei_unused = 0;
		reh->eh_entries = (uint16_t)(rn + 1);

		bdirty(lb);
		brelse(lb);
		bdirty(rb);
		brelse(rb);
		ext4_write_inode(ino, inode);
		*out_pblock = new_pblk;
		return 0;
	}

	ext4_free_block(new_pblk);
	inode->i_blocks_lo -= SECT2BLK;
	return -E_NO_DISK;
}

static void truncate_leaf_extents(struct ext4_extent_header *leh, u_int keep_blocks, u_int *freed_blks) {
	struct ext4_extent *ext = (struct ext4_extent *)(leh + 1);
	int n = (int)leh->eh_entries;

	for (int i = n - 1; i >= 0; i--) {
		u_int eb = ext[i].ee_block;
		u_int elen = ext_len(ext[i].ee_len);
		u_int estart = ext[i].ee_start_lo;

		if (eb + elen <= keep_blocks) {
			break;
		}
		if (eb >= keep_blocks) {
			for (u_int b = 0; b < elen; b++) {
				ext4_free_block(estart + b);
			}
			*freed_blks += elen;
			for (int j = i; j < (int)leh->eh_entries - 1; j++) {
				ext[j] = ext[j + 1];
			}
			memset(&ext[leh->eh_entries - 1], 0, sizeof(struct ext4_extent));
			leh->eh_entries--;
		} else {
			u_int keep_len = keep_blocks - eb;
			for (u_int b = keep_len; b < elen; b++) {
				ext4_free_block(estart + b);
			}
			*freed_blks += (elen - keep_len);
			ext[i].ee_len = ext_is_uninit(ext[i].ee_len)
					    ? (uint16_t)(0x8000U + keep_len)
					    : (uint16_t)keep_len;
		}
	}
}

int ext4_truncate_inode(u_int ino, struct ext4_inode *inode, u_int newsize) {
	ensure_extent_root(inode);
	u_int keep_blocks = (newsize == 0) ? 0 : ((newsize + BY2BLK - 1) / BY2BLK);
	u_int freed_blks = 0;

	struct ext4_extent_header *reh = (struct ext4_extent_header *)inode->i_block;
	if (reh->eh_depth == 0) {
		truncate_leaf_extents(reh, keep_blocks, &freed_blks);
	} else if (reh->eh_depth == 1) {
		struct ext4_extent_idx *ridx = (struct ext4_extent_idx *)(reh + 1);
		for (int i = (int)reh->eh_entries - 1; i >= 0; i--) {
			u_int leaf_bno = ridx[i].ei_leaf_lo;
			struct Buf *lb = bread(leaf_bno);
			struct ext4_extent_header *leh = (struct ext4_extent_header *)lb->data;
			truncate_leaf_extents(leh, keep_blocks, &freed_blks);
			if (leh->eh_entries == 0) {
				brelse(lb);
				ext4_free_block(leaf_bno);
				freed_blks += 1;
				for (int j = i; j < (int)reh->eh_entries - 1; j++) {
					ridx[j] = ridx[j + 1];
				}
				memset(&ridx[reh->eh_entries - 1], 0, sizeof(struct ext4_extent_idx));
				reh->eh_entries--;
			} else {
				struct ext4_extent *lext = (struct ext4_extent *)(leh + 1);
				ridx[i].ei_block = lext[0].ee_block;
				bdirty(lb);
				brelse(lb);
			}
		}
		if (reh->eh_entries == 0) {
			init_extent_root(inode);
		}
	}

	u_int freed_sects = freed_blks * SECT2BLK;
	if (inode->i_blocks_lo >= freed_sects) {
		inode->i_blocks_lo -= freed_sects;
	} else {
		inode->i_blocks_lo = 0;
	}

	// Zero tail bytes in the last retained block when shrinking within a block
	if (newsize < inode->i_size_lo && (newsize % BY2BLK) != 0) {
		u_int last_lblk = newsize / BY2BLK;
		u_int pblk = 0;
		if (ext4_map_block(ino, inode, last_lblk, 0, &pblk) == 0 && pblk != 0) {
			struct Buf *tb = bread(pblk);
			memset(tb->data + (newsize % BY2BLK), 0, BY2BLK - (newsize % BY2BLK));
			bdirty(tb);
			brelse(tb);
		}
	}

	inode->i_size_lo = newsize;
	return ext4_write_inode(ino, inode);
}

int ext4_set_size(u_int ino, u_int newsize) {
	struct ext4_inode node;
	int r = ext4_read_inode(ino, &node);
	if (r < 0) {
		return r;
	}
	if (newsize <= node.i_size_lo) {
		return ext4_truncate_inode(ino, &node, newsize);
	}

	// Grow file: allocate any unmapped blocks up to ceil(newsize / BY2BLK)
	u_int new_nblks = (newsize + BY2BLK - 1) / BY2BLK;
	u_int old_nblks = (node.i_size_lo + BY2BLK - 1) / BY2BLK;
	for (u_int b = old_nblks; b < new_nblks; b++) {
		u_int pblk = 0;
		if ((r = ext4_map_block(ino, &node, b, 1, &pblk)) < 0) {
			return r;
		}
	}
	node.i_size_lo = newsize;
	return ext4_write_inode(ino, &node);
}

/* ---------------- Directory Operations ---------------- */

int ext4_dir_iterate(u_int dir_ino, ext4_dirent_cb cb, void *arg) {
	struct ext4_inode dir;
	int r = ext4_read_inode(dir_ino, &dir);
	if (r < 0) {
		return r;
	}
	if (!ext4_inode_is_dir(&dir)) {
		return -E_INVAL;
	}

	u_int nblks = dir.i_size_lo / BY2BLK;
	for (u_int b = 0; b < nblks; b++) {
		u_int pblk = 0;
		if (ext4_map_block(dir_ino, &dir, b, 0, &pblk) < 0 || pblk == 0) {
			continue;
		}
		struct Buf *buf = bread(pblk);
		u_int off = 0;
		while (off + 8 <= BY2BLK) {
			struct ext4_dir_entry_2 *de = (struct ext4_dir_entry_2 *)(buf->data + off);
			if (de->rec_len < 8 || off + de->rec_len > BY2BLK) {
				break;
			}
			if (de->inode != 0 && de->name_len > 0) {
				cb(de->name, de->name_len, de->inode, de->file_type, arg);
			}
			off += de->rec_len;
		}
		brelse(buf);
	}
	return 0;
}

int ext4_dir_lookup(u_int dir_ino, const char *name, u_int *out_ino, u_int *out_ft) {
	struct ext4_inode dir;
	int r = ext4_read_inode(dir_ino, &dir);
	if (r < 0) {
		return r;
	}
	if (!ext4_inode_is_dir(&dir)) {
		return -E_INVAL;
	}

	u_int nlen = strlen(name);
	u_int nblks = dir.i_size_lo / BY2BLK;
	for (u_int b = 0; b < nblks; b++) {
		u_int pblk = 0;
		if (ext4_map_block(dir_ino, &dir, b, 0, &pblk) < 0 || pblk == 0) {
			continue;
		}
		struct Buf *buf = bread(pblk);
		u_int off = 0;
		while (off + 8 <= BY2BLK) {
			struct ext4_dir_entry_2 *de = (struct ext4_dir_entry_2 *)(buf->data + off);
			if (de->rec_len < 8 || off + de->rec_len > BY2BLK) {
				break;
			}
			if (de->inode != 0 && de->name_len == nlen &&
			    bytes_eq(de->name, name, nlen)) {
				u_int found_ino = de->inode;
				u_int found_ft = de->file_type;
				brelse(buf);
				if (out_ino) {
					*out_ino = found_ino;
				}
				if (out_ft) {
					*out_ft = found_ft;
				}
				return 0;
			}
			off += de->rec_len;
		}
		brelse(buf);
	}
	return -E_NOT_FOUND;
}

static int ext4_dir_add(u_int dir_ino, const char *name, u_int child_ino, u_int ft) {
	u_int nlen = strlen(name);
	if (nlen == 0 || nlen > EXT4_NAME_LEN) {
		return -E_INVAL;
	}

	struct ext4_inode dir;
	int r = ext4_read_inode(dir_ino, &dir);
	if (r < 0) {
		return r;
	}
	if (!ext4_inode_is_dir(&dir)) {
		return -E_INVAL;
	}

	// Clear HTree index flag when mutating directory linearly
	if (dir.i_flags & EXT4_INDEX_FL) {
		dir.i_flags &= ~EXT4_INDEX_FL;
		ext4_write_inode(dir_ino, &dir);
	}

	u_int need = EXT4_DIR_REC_LEN(nlen);
	u_int nblks = dir.i_size_lo / BY2BLK;

	for (u_int b = 0; b < nblks; b++) {
		u_int pblk = 0;
		if (ext4_map_block(dir_ino, &dir, b, 0, &pblk) < 0 || pblk == 0) {
			continue;
		}
		struct Buf *buf = bread(pblk);
		u_int off = 0;
		while (off + 8 <= BY2BLK) {
			struct ext4_dir_entry_2 *de = (struct ext4_dir_entry_2 *)(buf->data + off);
			if (de->rec_len < 8 || off + de->rec_len > BY2BLK) {
				break;
			}
			if (de->inode == 0 && de->rec_len >= need) {
				de->inode = child_ino;
				de->name_len = (uint8_t)nlen;
				de->file_type = (uint8_t)ft;
				memcpy(de->name, name, nlen);
				bdirty(buf);
				brelse(buf);
				return 0;
			}
			if (de->inode != 0) {
				u_int used = EXT4_DIR_REC_LEN(de->name_len);
				if (de->rec_len >= used + need) {
					uint16_t rem = (uint16_t)(de->rec_len - used);
					de->rec_len = (uint16_t)used;
					struct ext4_dir_entry_2 *nde =
					    (struct ext4_dir_entry_2 *)(buf->data + off + used);
					nde->inode = child_ino;
					nde->rec_len = rem;
					nde->name_len = (uint8_t)nlen;
					nde->file_type = (uint8_t)ft;
					memcpy(nde->name, name, nlen);
					bdirty(buf);
					brelse(buf);
					return 0;
				}
			}
			off += de->rec_len;
		}
		brelse(buf);
	}

	// Allocate a new directory block at the end
	u_int new_pblk = 0;
	if ((r = ext4_map_block(dir_ino, &dir, nblks, 1, &new_pblk)) < 0) {
		return r;
	}
	dir.i_size_lo += BY2BLK;
	ext4_write_inode(dir_ino, &dir);

	struct Buf *buf = bread(new_pblk);
	memset(buf->data, 0, BY2BLK);
	struct ext4_dir_entry_2 *de = (struct ext4_dir_entry_2 *)buf->data;
	de->inode = child_ino;
	de->rec_len = BY2BLK;
	de->name_len = (uint8_t)nlen;
	de->file_type = (uint8_t)ft;
	memcpy(de->name, name, nlen);
	bdirty(buf);
	brelse(buf);
	return 0;
}

static int ext4_dir_remove_entry(u_int dir_ino, const char *name) {
	struct ext4_inode dir;
	int r = ext4_read_inode(dir_ino, &dir);
	if (r < 0) {
		return r;
	}
	u_int nlen = strlen(name);
	u_int nblks = dir.i_size_lo / BY2BLK;

	for (u_int b = 0; b < nblks; b++) {
		u_int pblk = 0;
		if (ext4_map_block(dir_ino, &dir, b, 0, &pblk) < 0 || pblk == 0) {
			continue;
		}
		struct Buf *buf = bread(pblk);
		u_int off = 0;
		struct ext4_dir_entry_2 *prev = NULL;
		while (off + 8 <= BY2BLK) {
			struct ext4_dir_entry_2 *de = (struct ext4_dir_entry_2 *)(buf->data + off);
			if (de->rec_len < 8 || off + de->rec_len > BY2BLK) {
				break;
			}
			if (de->inode != 0 && de->name_len == nlen &&
			    bytes_eq(de->name, name, nlen)) {
				if (prev != NULL) {
					prev->rec_len = (uint16_t)(prev->rec_len + de->rec_len);
				} else {
					de->inode = 0;
				}
				bdirty(buf);
				brelse(buf);
				if (dir.i_flags & EXT4_INDEX_FL) {
					dir.i_flags &= ~EXT4_INDEX_FL;
					ext4_write_inode(dir_ino, &dir);
				}
				return 0;
			}
			prev = de;
			off += de->rec_len;
		}
		brelse(buf);
	}
	return -E_NOT_FOUND;
}

static int ext4_dir_is_empty(u_int dir_ino) {
	struct ext4_inode dir;
	if (ext4_read_inode(dir_ino, &dir) < 0) {
		return 0;
	}
	u_int nblks = dir.i_size_lo / BY2BLK;
	for (u_int b = 0; b < nblks; b++) {
		u_int pblk = 0;
		if (ext4_map_block(dir_ino, &dir, b, 0, &pblk) < 0 || pblk == 0) {
			continue;
		}
		struct Buf *buf = bread(pblk);
		u_int off = 0;
		while (off + 8 <= BY2BLK) {
			struct ext4_dir_entry_2 *de = (struct ext4_dir_entry_2 *)(buf->data + off);
			if (de->rec_len < 8 || off + de->rec_len > BY2BLK) {
				break;
			}
			if (de->inode != 0) {
				int is_dot = (de->name_len == 1 && de->name[0] == '.');
				int is_dotdot = (de->name_len == 2 && de->name[0] == '.' && de->name[1] == '.');
				if (!is_dot && !is_dotdot) {
					brelse(buf);
					return 0;
				}
			}
			off += de->rec_len;
		}
		brelse(buf);
	}
	return 1;
}

static void ext4_dir_set_dotdot(u_int dir_ino, u_int new_parent_ino) {
	struct ext4_inode dir;
	if (ext4_read_inode(dir_ino, &dir) < 0) {
		return;
	}
	u_int pblk = 0;
	if (ext4_map_block(dir_ino, &dir, 0, 0, &pblk) < 0 || pblk == 0) {
		return;
	}
	struct Buf *buf = bread(pblk);
	u_int off = 0;
	while (off + 8 <= BY2BLK) {
		struct ext4_dir_entry_2 *de = (struct ext4_dir_entry_2 *)(buf->data + off);
		if (de->rec_len < 8 || off + de->rec_len > BY2BLK) {
			break;
		}
		if (de->inode != 0 && de->name_len == 2 &&
		    de->name[0] == '.' && de->name[1] == '.') {
			de->inode = new_parent_ino;
			bdirty(buf);
			break;
		}
		off += de->rec_len;
	}
	brelse(buf);
}

int ext4_lookup_path(const char *path, u_int *out_ino, struct ext4_inode *out_inode) {
	if (path == NULL) {
		return -E_BAD_PATH;
	}
	while (*path == '/') {
		path++;
	}
	u_int cur_ino = EXT4_ROOT_INO;
	struct ext4_inode cur_node;
	int r = ext4_read_inode(cur_ino, &cur_node);
	if (r < 0) {
		return r;
	}

	while (*path != '\0') {
		if (!ext4_inode_is_dir(&cur_node)) {
			return -E_NOT_FOUND;
		}
		char comp[EXT4_NAME_LEN + 1];
		u_int clen = 0;
		while (*path != '\0' && *path != '/') {
			if (clen >= EXT4_NAME_LEN) {
				return -E_BAD_PATH;
			}
			comp[clen++] = *path++;
		}
		comp[clen] = '\0';
		while (*path == '/') {
			path++;
		}

		u_int next_ino = 0;
		if ((r = ext4_dir_lookup(cur_ino, comp, &next_ino, NULL)) < 0) {
			return r;
		}
		cur_ino = next_ino;
		if ((r = ext4_read_inode(cur_ino, &cur_node)) < 0) {
			return r;
		}
	}

	if (out_ino) {
		*out_ino = cur_ino;
	}
	if (out_inode) {
		*out_inode = cur_node;
	}
	return 0;
}

static int split_parent_path(const char *path, u_int *parent_ino, char *leaf_name) {
	if (path == NULL || path[0] == '\0') {
		return -E_BAD_PATH;
	}
	char norm[MAXPATHLEN];
	u_int l = strlen(path);
	if (l >= MAXPATHLEN) {
		return -E_BAD_PATH;
	}
	strcpy(norm, path);
	while (l > 1 && norm[l - 1] == '/') {
		norm[--l] = '\0';
	}
	if (strcmp(norm, "/") == 0) {
		return -E_INVAL;
	}

	int last_slash = -1;
	for (int i = 0; norm[i] != '\0'; i++) {
		if (norm[i] == '/') {
			last_slash = i;
		}
	}

	char parent_path[MAXPATHLEN];
	const char *base;
	if (last_slash < 0) {
		strcpy(parent_path, "/");
		base = norm;
	} else if (last_slash == 0) {
		strcpy(parent_path, "/");
		base = norm + 1;
	} else {
		memcpy(parent_path, norm, last_slash);
		parent_path[last_slash] = '\0';
		base = norm + last_slash + 1;
	}

	u_int blen = strlen(base);
	if (blen == 0 || blen > EXT4_NAME_LEN ||
	    strcmp(base, ".") == 0 || strcmp(base, "..") == 0) {
		return -E_BAD_PATH;
	}
	strcpy(leaf_name, base);

	struct ext4_inode pnode;
	int r = ext4_lookup_path(parent_path, parent_ino, &pnode);
	if (r < 0) {
		return r;
	}
	if (!ext4_inode_is_dir(&pnode)) {
		return -E_BAD_PATH;
	}
	return 0;
}

int ext4_create(const char *path, int is_dir, u_int *out_ino) {
	u_int parent_ino;
	char name[EXT4_NAME_LEN + 1];
	int r = split_parent_path(path, &parent_ino, name);
	if (r < 0) {
		return r;
	}

	u_int existing;
	if (ext4_dir_lookup(parent_ino, name, &existing, NULL) == 0) {
		return -E_FILE_EXISTS;
	}

	u_int child_ino;
	if ((r = ext4_alloc_inode(is_dir, &child_ino)) < 0) {
		return r;
	}

	if (is_dir) {
		struct ext4_inode cnode;
		ext4_read_inode(child_ino, &cnode);
		u_int pblk = 0;
		if ((r = ext4_map_block(child_ino, &cnode, 0, 1, &pblk)) < 0) {
			ext4_free_inode(child_ino, 1);
			return r;
		}
		cnode.i_size_lo = BY2BLK;
		ext4_write_inode(child_ino, &cnode);

		struct Buf *b = bread(pblk);
		memset(b->data, 0, BY2BLK);
		struct ext4_dir_entry_2 *dot = (struct ext4_dir_entry_2 *)b->data;
		dot->inode = child_ino;
		dot->rec_len = 12;
		dot->name_len = 1;
		dot->file_type = EXT4_FT_DIR;
		dot->name[0] = '.';

		struct ext4_dir_entry_2 *dotdot = (struct ext4_dir_entry_2 *)(b->data + 12);
		dotdot->inode = parent_ino;
		dotdot->rec_len = BY2BLK - 12;
		dotdot->name_len = 2;
		dotdot->file_type = EXT4_FT_DIR;
		dotdot->name[0] = '.';
		dotdot->name[1] = '.';
		bdirty(b);
		brelse(b);
	}

	u_int ft = is_dir ? EXT4_FT_DIR : EXT4_FT_REG_FILE;
	if ((r = ext4_dir_add(parent_ino, name, child_ino, ft)) < 0) {
		if (is_dir) {
			struct ext4_inode cnode;
			ext4_read_inode(child_ino, &cnode);
			ext4_truncate_inode(child_ino, &cnode, 0);
		}
		ext4_free_inode(child_ino, is_dir);
		return r;
	}

	if (is_dir) {
		struct ext4_inode pnode;
		ext4_read_inode(parent_ino, &pnode);
		pnode.i_links_count++;
		ext4_write_inode(parent_ino, &pnode);
	}

	if (out_ino) {
		*out_ino = child_ino;
	}
	return 0;
}

static int ext4_unlink_at(u_int parent_ino, const char *name) {
	u_int target_ino;
	int r = ext4_dir_lookup(parent_ino, name, &target_ino, NULL);
	if (r < 0) {
		return r;
	}
	if (target_ino == EXT4_ROOT_INO) {
		return -E_INVAL;
	}

	struct ext4_inode tnode;
	if ((r = ext4_read_inode(target_ino, &tnode)) < 0) {
		return r;
	}

	int is_dir = ext4_inode_is_dir(&tnode);
	if (is_dir && !ext4_dir_is_empty(target_ino)) {
		return -E_INVAL;
	}

	if ((r = ext4_dir_remove_entry(parent_ino, name)) < 0) {
		return r;
	}

	if (is_dir) {
		struct ext4_inode pnode;
		ext4_read_inode(parent_ino, &pnode);
		if (pnode.i_links_count > 2) {
			pnode.i_links_count--;
			ext4_write_inode(parent_ino, &pnode);
		}
		ext4_truncate_inode(target_ino, &tnode, 0);
		ext4_free_inode(target_ino, 1);
	} else {
		if (tnode.i_links_count > 1) {
			tnode.i_links_count--;
			ext4_write_inode(target_ino, &tnode);
		} else {
			ext4_truncate_inode(target_ino, &tnode, 0);
			ext4_free_inode(target_ino, 0);
		}
	}
	return 0;
}

int ext4_remove(const char *path) {
	u_int parent_ino;
	char name[EXT4_NAME_LEN + 1];
	int r = split_parent_path(path, &parent_ino, name);
	if (r < 0) {
		return r;
	}
	return ext4_unlink_at(parent_ino, name);
}

int ext4_rename(const char *oldpath, const char *newpath) {
	u_int old_dir, new_dir;
	char old_name[EXT4_NAME_LEN + 1];
	char new_name[EXT4_NAME_LEN + 1];

	int r = split_parent_path(oldpath, &old_dir, old_name);
	if (r < 0) {
		return r;
	}
	r = split_parent_path(newpath, &new_dir, new_name);
	if (r < 0) {
		return r;
	}

	u_int src_ino;
	if ((r = ext4_dir_lookup(old_dir, old_name, &src_ino, NULL)) < 0) {
		return r;
	}
	if (old_dir == new_dir && strcmp(old_name, new_name) == 0) {
		return 0;
	}

	struct ext4_inode src_node;
	if ((r = ext4_read_inode(src_ino, &src_node)) < 0) {
		return r;
	}
	int src_is_dir = ext4_inode_is_dir(&src_node);

	// Prevent moving a directory into itself or a descendant of itself
	if (src_is_dir) {
		u_int walk = new_dir;
		for (int depth = 0; depth < 64 && walk != EXT4_ROOT_INO; depth++) {
			if (walk == src_ino) {
				return -E_INVAL;
			}
			u_int up = 0;
			if (ext4_dir_lookup(walk, "..", &up, NULL) < 0 || up == walk) {
				break;
			}
			walk = up;
		}
	}

	u_int dst_ino;
	if (ext4_dir_lookup(new_dir, new_name, &dst_ino, NULL) == 0) {
		if (dst_ino == src_ino) {
			return 0;
		}
		struct ext4_inode dst_node;
		if ((r = ext4_read_inode(dst_ino, &dst_node)) < 0) {
			return r;
		}
		int dst_is_dir = ext4_inode_is_dir(&dst_node);
		if (src_is_dir != dst_is_dir) {
			return -E_INVAL;
		}
		if (dst_is_dir && !ext4_dir_is_empty(dst_ino)) {
			return -E_INVAL;
		}
		if ((r = ext4_unlink_at(new_dir, new_name)) < 0) {
			return r;
		}
	}

	u_int ft = src_is_dir ? EXT4_FT_DIR : EXT4_FT_REG_FILE;
	if ((r = ext4_dir_add(new_dir, new_name, src_ino, ft)) < 0) {
		return r;
	}
	if ((r = ext4_dir_remove_entry(old_dir, old_name)) < 0) {
		return r;
	}

	if (src_is_dir && old_dir != new_dir) {
		ext4_dir_set_dotdot(src_ino, new_dir);
		struct ext4_inode old_p, new_p;
		ext4_read_inode(old_dir, &old_p);
		if (old_p.i_links_count > 2) {
			old_p.i_links_count--;
			ext4_write_inode(old_dir, &old_p);
		}
		ext4_read_inode(new_dir, &new_p);
		new_p.i_links_count++;
		ext4_write_inode(new_dir, &new_p);
	}
	return 0;
}
