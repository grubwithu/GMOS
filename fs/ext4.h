#ifndef _FS_EXT4_H_
#define _FS_EXT4_H_

#include <stdint.h>
#include <types.h>

#define EXT4_SUPER_MAGIC 0xEF53
#define EXT4_SUPER_OFFSET 1024
#define EXT4_ROOT_INO 2

#define EXT4_S_IFMT   0xF000
#define EXT4_S_IFREG  0x8000
#define EXT4_S_IFDIR  0x4000
#define EXT4_S_IFLNK  0xA000

#define EXT4_INDEX_FL   0x00001000
#define EXT4_EXTENTS_FL 0x00080000

#define EXT4_EXT_MAGIC  0xF30A

#define EXT4_FT_UNKNOWN  0
#define EXT4_FT_REG_FILE 1
#define EXT4_FT_DIR      2
#define EXT4_FT_SYMLINK  7

#define EXT4_NAME_LEN 255
#define EXT4_DIR_REC_LEN(name_len) (((8 + (u_int)(name_len) + 3U) & ~3U))

struct ext4_super_block {
	uint32_t s_inodes_count;         // 0x00
	uint32_t s_blocks_count_lo;      // 0x04
	uint32_t s_r_blocks_count_lo;    // 0x08
	uint32_t s_free_blocks_count_lo; // 0x0C
	uint32_t s_free_inodes_count;    // 0x10
	uint32_t s_first_data_block;     // 0x14
	uint32_t s_log_block_size;       // 0x18
	uint32_t s_log_cluster_size;     // 0x1C
	uint32_t s_blocks_per_group;     // 0x20
	uint32_t s_clusters_per_group;   // 0x24
	uint32_t s_inodes_per_group;     // 0x28
	uint32_t s_mtime;                // 0x2C
	uint32_t s_wtime;                // 0x30
	uint16_t s_mnt_count;            // 0x34
	uint16_t s_max_mnt_count;        // 0x36
	uint16_t s_magic;                // 0x38
	uint16_t s_state;                // 0x3A
	uint16_t s_errors;               // 0x3C
	uint16_t s_minor_rev_level;      // 0x3E
	uint32_t s_lastcheck;            // 0x40
	uint32_t s_checkinterval;        // 0x44
	uint32_t s_creator_os;           // 0x48
	uint32_t s_rev_level;            // 0x4C
	uint16_t s_def_resuid;           // 0x50
	uint16_t s_def_resgid;           // 0x52
	uint32_t s_first_ino;            // 0x54
	uint16_t s_inode_size;           // 0x58
	uint16_t s_block_group_nr;       // 0x5A
	uint32_t s_feature_compat;       // 0x5C
	uint32_t s_feature_incompat;     // 0x60
	uint32_t s_feature_ro_compat;    // 0x64
	uint8_t  s_uuid[16];             // 0x68
	char     s_volume_name[16];      // 0x78
	char     s_last_mounted[64];     // 0x88
	uint32_t s_algorithm_usage_bitmap; // 0xC8
	uint8_t  s_prealloc_blocks;      // 0xCC
	uint8_t  s_prealloc_dir_blocks;  // 0xCD
	uint16_t s_reserved_gdt_blocks;  // 0xCE
	uint8_t  s_journal_uuid[16];     // 0xD0
	uint32_t s_journal_inum;         // 0xE0
	uint32_t s_journal_dev;          // 0xE4
	uint32_t s_last_orphan;          // 0xE8
	uint32_t s_hash_seed[4];         // 0xEC
	uint8_t  s_def_hash_version;     // 0xFC
	uint8_t  s_jnl_backup_type;      // 0xFD
	uint16_t s_desc_size;            // 0xFE
	uint32_t s_default_mount_opts;   // 0x100
	uint32_t s_first_meta_bg;        // 0x104
	uint32_t s_mkfs_time;            // 0x108
	uint32_t s_jnl_blocks[17];       // 0x10C
	uint32_t s_blocks_count_hi;      // 0x150
	uint32_t s_r_blocks_count_hi;    // 0x154
	uint32_t s_free_blocks_count_hi; // 0x158
	uint16_t s_min_extra_isize;      // 0x15C
	uint16_t s_want_extra_isize;     // 0x15E
	uint8_t  s_pad[1024 - 0x160];
} __attribute__((packed));

struct ext4_group_desc {
	uint32_t bg_block_bitmap_lo;      // 0x00
	uint32_t bg_inode_bitmap_lo;      // 0x04
	uint32_t bg_inode_table_lo;       // 0x08
	uint16_t bg_free_blocks_count_lo; // 0x0C
	uint16_t bg_free_inodes_count_lo; // 0x0E
	uint16_t bg_used_dirs_count_lo;   // 0x10
	uint16_t bg_flags;                // 0x12
	uint32_t bg_exclude_bitmap_lo;    // 0x14
	uint16_t bg_block_bitmap_csum_lo; // 0x18
	uint16_t bg_inode_bitmap_csum_lo; // 0x1A
	uint16_t bg_itable_unused_lo;     // 0x1C
	uint16_t bg_checksum;             // 0x1E
} __attribute__((packed));

struct ext4_inode {
	uint16_t i_mode;        // 0x00
	uint16_t i_uid;         // 0x02
	uint32_t i_size_lo;     // 0x04
	uint32_t i_atime;       // 0x08
	uint32_t i_ctime;       // 0x0C
	uint32_t i_mtime;       // 0x10
	uint32_t i_dtime;       // 0x14
	uint16_t i_gid;         // 0x18
	uint16_t i_links_count; // 0x1A
	uint32_t i_blocks_lo;   // 0x1C
	uint32_t i_flags;       // 0x20
	uint32_t i_osd1;        // 0x24
	uint32_t i_block[15];   // 0x28 .. 0x63
	uint32_t i_generation;  // 0x64
	uint32_t i_file_acl_lo; // 0x68
	uint32_t i_size_high;   // 0x6C
	uint32_t i_obso_faddr;  // 0x70
	uint8_t  i_osd2[12];    // 0x74 .. 0x7F
	uint16_t i_extra_isize; // 0x80 (128)
	uint16_t i_checksum_hi; // 0x82
	uint8_t  i_extra_pad[124]; // 0x84 .. 0xFF
} __attribute__((packed));

struct ext4_extent_header {
	uint16_t eh_magic;      // 0xF30A
	uint16_t eh_entries;    // number of valid entries
	uint16_t eh_max;        // capacity of store in entries
	uint16_t eh_depth;      // 0 = leaf, >0 = internal index node
	uint32_t eh_generation;
} __attribute__((packed));

struct ext4_extent {
	uint32_t ee_block;      // first logical block extent covers
	uint16_t ee_len;        // number of blocks covered by extent
	uint16_t ee_start_hi;   // high 16 bits of physical block
	uint32_t ee_start_lo;   // low 32 bits of physical block
} __attribute__((packed));

struct ext4_extent_idx {
	uint32_t ei_block;      // index covers logical blocks from 'block'
	uint32_t ei_leaf_lo;    // pointer to the physical block of the next level
	uint16_t ei_leaf_hi;    // high 16 bits of physical block
	uint16_t ei_unused;
} __attribute__((packed));

struct ext4_dir_entry_2 {
	uint32_t inode;
	uint16_t rec_len;
	uint8_t  name_len;
	uint8_t  file_type;
	char     name[EXT4_NAME_LEN];
} __attribute__((packed));

_Static_assert(sizeof(struct ext4_super_block) == 1024, "ext4_super_block size");
_Static_assert(sizeof(struct ext4_group_desc) == 32, "ext4_group_desc size");
_Static_assert(sizeof(struct ext4_inode) == 256, "ext4_inode size");
_Static_assert(sizeof(struct ext4_extent_header) == 12, "ext4_extent_header size");
_Static_assert(sizeof(struct ext4_extent) == 12, "ext4_extent size");
_Static_assert(sizeof(struct ext4_extent_idx) == 12, "ext4_extent_idx size");

typedef void (*ext4_dirent_cb)(const char *name, u_int name_len, u_int ino, u_int file_type, void *arg);

void ext4_init(void);
void ext4_sync(void);

int ext4_alloc_block(u_int *out_bno);
void ext4_free_block(u_int bno);
int ext4_alloc_inode(int is_dir, u_int *out_ino);
void ext4_free_inode(u_int ino, int is_dir);

int ext4_read_inode(u_int ino, struct ext4_inode *out);
int ext4_write_inode(u_int ino, const struct ext4_inode *in);

static inline int ext4_inode_is_dir(const struct ext4_inode *in) {
	return (in->i_mode & EXT4_S_IFMT) == EXT4_S_IFDIR;
}

int ext4_map_block(u_int ino, struct ext4_inode *inode, u_int lblock, int create, u_int *out_pblock);
int ext4_truncate_inode(u_int ino, struct ext4_inode *inode, u_int newsize);
int ext4_set_size(u_int ino, u_int newsize);

int ext4_dir_lookup(u_int dir_ino, const char *name, u_int *out_ino, u_int *out_ft);
int ext4_dir_iterate(u_int dir_ino, ext4_dirent_cb cb, void *arg);
int ext4_lookup_path(const char *path, u_int *out_ino, struct ext4_inode *out_inode);

int ext4_create(const char *path, int is_dir, u_int *out_ino);
int ext4_remove(const char *path);
int ext4_rename(const char *oldpath, const char *newpath);

#endif
