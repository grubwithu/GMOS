/*
 * Pure-C ext4 File System Server (EL03) -
 * serves microkernel IPC requests from client environments.
 */

#include "bcache.h"
#include "ext4.h"
#include "serv.h"
#include <fd.h>
#include <fsreq.h>
#include <lib.h>
#include <mmu.h>

struct Open {
	u_int o_ino;        // ext4 inode number
	u_int o_isdir;      // 1 if synthetic directory snapshot, 0 if regular file
	u_int o_dir_npages; // number of allocated pages at DIRSNAP_VA(slot, p)
	u_int o_fileid;     // unique open file handle id
	int o_mode;         // open mode flags
	struct Filefd *o_ff;
};

#define MAXOPEN 1024
#define FILEVA 0x60000000UL

// Per-open-slot directory snapshot region: [0x30000000, 0x34000000)
#define DIRSNAP_BASE_VA 0x30000000UL
#define MAX_DIRSNAP_PAGES 16
#define DIRSNAP_VA(slot, pg) \
	(DIRSNAP_BASE_VA + (((u_long)(slot) * MAX_DIRSNAP_PAGES + (u_long)(pg)) * BY2PG))

// Virtual address at which to receive page mappings containing client requests.
#define REQVA 0x0ffff000UL

struct Open opentab[MAXOPEN] = {{0, 0, 0, 0, 1, NULL}};

static void open_free_dirsnap(struct Open *o) {
	int slot = (int)(o - opentab);
	for (u_int p = 0; p < o->o_dir_npages; p++) {
		syscall_mem_unmap(0, (void *)DIRSNAP_VA(slot, p));
	}
	o->o_dir_npages = 0;
}

void serve_init(void) {
	u_long va = FILEVA;
	for (int i = 0; i < MAXOPEN; i++) {
		opentab[i].o_ino = 0;
		opentab[i].o_isdir = 0;
		opentab[i].o_dir_npages = 0;
		opentab[i].o_fileid = i;
		opentab[i].o_ff = (struct Filefd *)va;
		va += BY2PG;
	}
}

int open_alloc(struct Open **o) {
	int r;
	for (int i = 0; i < MAXOPEN; i++) {
		switch (pageref(opentab[i].o_ff)) {
		case 0:
			if ((r = syscall_mem_alloc(0, opentab[i].o_ff,
						   PTE_V | PTE_W | PTE_R | PTE_U | PTE_D | PTE_LIBRARY)) < 0) {
				return r;
			}
			/* fallthrough */
		case 1:
			open_free_dirsnap(&opentab[i]);
			opentab[i].o_ino = 0;
			opentab[i].o_isdir = 0;
			opentab[i].o_fileid += MAXOPEN;
			*o = &opentab[i];
			memset((void *)opentab[i].o_ff, 0, BY2PG);
			return (int)(*o)->o_fileid;
		}
	}
	return -E_MAX_OPEN;
}

int open_lookup(u_int envid, u_int fileid, struct Open **po) {
	(void)envid;
	struct Open *o = &opentab[fileid % MAXOPEN];
	if (pageref(o->o_ff) <= 1 || o->o_fileid != fileid) {
		return -E_INVAL;
	}
	*po = o;
	return 0;
}

struct dir_snap_ctx {
	struct Open *o;
	int slot;
	u_int count;
	int err;
};

static void dir_snap_cb(const char *name, u_int name_len, u_int child_ino, u_int file_type, void *arg) {
	struct dir_snap_ctx *ctx = (struct dir_snap_ctx *)arg;
	if (ctx->err < 0) {
		return;
	}
	// Skip '.' and '..' so ls, rm -r, and sh tab completion see real child entries
	if ((name_len == 1 && name[0] == '.') ||
	    (name_len == 2 && name[0] == '.' && name[1] == '.')) {
		return;
	}
	if (ctx->count >= MAX_DIRSNAP_PAGES * FILE2BLK) {
		return;
	}

	u_int pg = ctx->count / FILE2BLK;
	u_int idx_in_pg = ctx->count % FILE2BLK;
	if (pg >= ctx->o->o_dir_npages) {
		void *va = (void *)DIRSNAP_VA(ctx->slot, pg);
		int r = syscall_mem_alloc(0, va, PTE_V | PTE_W | PTE_R | PTE_U | PTE_D | PTE_LIBRARY);
		if (r < 0) {
			ctx->err = r;
			return;
		}
		memset(va, 0, BY2PG);
		ctx->o->o_dir_npages = pg + 1;
	}

	struct ext4_inode cnode;
	u_int fsize = 0;
	u_int ftype = (file_type == EXT4_FT_DIR) ? FTYPE_DIR : FTYPE_REG;
	if (ext4_read_inode(child_ino, &cnode) == 0) {
		fsize = cnode.i_size_lo;
		ftype = ext4_inode_is_dir(&cnode) ? FTYPE_DIR : FTYPE_REG;
	}

	struct File *ents = (struct File *)DIRSNAP_VA(ctx->slot, pg);
	struct File *f = &ents[idx_in_pg];
	memset(f, 0, sizeof(*f));
	u_int clen = (name_len < MAXNAMELEN - 1) ? name_len : (MAXNAMELEN - 1);
	memcpy(f->f_name, name, clen);
	f->f_name[clen] = '\0';
	f->f_size = fsize;
	f->f_type = ftype;
	ctx->count++;
}

static int build_dir_snapshot(struct Open *o, u_int dir_ino, u_int *out_size) {
	open_free_dirsnap(o);
	struct dir_snap_ctx ctx;
	ctx.o = o;
	ctx.slot = (int)(o - opentab);
	ctx.count = 0;
	ctx.err = 0;

	int r = ext4_dir_iterate(dir_ino, dir_snap_cb, &ctx);
	if (r < 0) {
		open_free_dirsnap(o);
		return r;
	}
	if (ctx.err < 0) {
		open_free_dirsnap(o);
		return ctx.err;
	}
	*out_size = ctx.count * sizeof(struct File);
	return 0;
}

static void extract_basename(const char *path, char *out_name) {
	int len = strlen(path);
	while (len > 1 && path[len - 1] == '/') {
		len--;
	}
	if (len == 0 || (len == 1 && path[0] == '/')) {
		strcpy(out_name, "/");
		return;
	}
	int start = len - 1;
	while (start > 0 && path[start - 1] != '/') {
		start--;
	}
	int nlen = len - start;
	if (nlen >= MAXNAMELEN) {
		nlen = MAXNAMELEN - 1;
	}
	memcpy(out_name, path + start, nlen);
	out_name[nlen] = '\0';
}

void serve_open(u_int envid, struct Fsreq_open *rq) {
	struct Open *o;
	int r;

	if ((r = open_alloc(&o)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}

	u_int ino = 0;
	struct ext4_inode node;
	int mutated = 0;

	r = ext4_lookup_path(rq->req_path, &ino, &node);
	if (r < 0) {
		if ((rq->req_omode & O_CREAT) && r == -E_NOT_FOUND) {
			int want_dir = (rq->req_omode & O_MKDIR) ? 1 : 0;
			if ((r = ext4_create(rq->req_path, want_dir, &ino)) < 0) {
				ipc_send(envid, r, 0, 0);
				return;
			}
			ext4_read_inode(ino, &node);
			mutated = 1;
		} else {
			ipc_send(envid, r, 0, 0);
			return;
		}
	} else if ((rq->req_omode & O_EXCL) && (rq->req_omode & O_CREAT)) {
		ipc_send(envid, -E_FILE_EXISTS, 0, 0);
		return;
	}

	int isdir = ext4_inode_is_dir(&node);
	if (!isdir && (rq->req_omode & O_TRUNC)) {
		if ((r = ext4_truncate_inode(ino, &node, 0)) < 0) {
			ipc_send(envid, r, 0, 0);
			return;
		}
		mutated = 1;
	}

	if (mutated) {
		ext4_sync();
	}

	u_int exposed_size = node.i_size_lo;
	if (isdir) {
		if ((r = build_dir_snapshot(o, ino, &exposed_size)) < 0) {
			ipc_send(envid, r, 0, 0);
			return;
		}
	}

	o->o_ino = ino;
	o->o_isdir = isdir ? 1 : 0;
	o->o_mode = rq->req_omode;

	struct Filefd *ff = o->o_ff;
	memset(&ff->f_file, 0, sizeof(ff->f_file));
	extract_basename(rq->req_path, ff->f_file.f_name);
	ff->f_file.f_size = exposed_size;
	ff->f_file.f_type = isdir ? FTYPE_DIR : FTYPE_REG;
	ff->f_fileid = o->o_fileid;
	ff->f_fd.fd_omode = o->o_mode;
	ff->f_fd.fd_offset = 0;
	ff->f_fd.fd_dev_id = devfile.dev_id;

	ipc_send(envid, 0, o->o_ff, PTE_D | PTE_V | PTE_W | PTE_R | PTE_U | PTE_LIBRARY);
}

void serve_map(u_int envid, struct Fsreq_map *rq) {
	struct Open *pOpen;
	int r;

	if ((r = open_lookup(envid, rq->req_fileid, &pOpen)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}

	u_int filebno = rq->req_offset / BY2BLK;

	if (pOpen->o_isdir) {
		if (filebno >= pOpen->o_dir_npages) {
			ipc_send(envid, -E_INVAL, 0, 0);
			return;
		}
		int slot = (int)(pOpen - opentab);
		void *va = (void *)DIRSNAP_VA(slot, filebno);
		ipc_send(envid, 0, va, PTE_D | PTE_V | PTE_W | PTE_R | PTE_U | PTE_LIBRARY);
		return;
	}

	struct ext4_inode node;
	if ((r = ext4_read_inode(pOpen->o_ino, &node)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}

	u_int nblks = (node.i_size_lo + BY2BLK - 1) / BY2BLK;
	if (filebno >= nblks) {
		ipc_send(envid, -E_INVAL, 0, 0);
		return;
	}

	u_int pblk = 0;
	if ((r = ext4_map_block(pOpen->o_ino, &node, filebno, 1, &pblk)) < 0 || pblk == 0) {
		ipc_send(envid, (r < 0) ? r : -E_NO_DISK, 0, 0);
		return;
	}

	struct Buf *b = bread(pblk);
	if ((pOpen->o_mode & O_ACCMODE) != O_RDONLY) {
		bdirty(b);
	}
	void *va = b->data;
	brelse(b);

	ipc_send(envid, 0, va, PTE_D | PTE_V | PTE_W | PTE_R | PTE_U | PTE_LIBRARY);
}

void serve_set_size(u_int envid, struct Fsreq_set_size *rq) {
	struct Open *pOpen;
	int r;

	if ((r = open_lookup(envid, rq->req_fileid, &pOpen)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}
	if (pOpen->o_isdir) {
		ipc_send(envid, -E_INVAL, 0, 0);
		return;
	}
	if ((r = ext4_set_size(pOpen->o_ino, rq->req_size)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}

	// Sync shared Filefd size across all active handles to this inode
	for (int i = 0; i < MAXOPEN; i++) {
		if (opentab[i].o_ino == pOpen->o_ino && !opentab[i].o_isdir &&
		    pageref(opentab[i].o_ff) > 1) {
			opentab[i].o_ff->f_file.f_size = rq->req_size;
		}
	}

	ipc_send(envid, 0, 0, 0);
}

void serve_close(u_int envid, struct Fsreq_close *rq) {
	struct Open *pOpen;
	int r;

	if ((r = open_lookup(envid, rq->req_fileid, &pOpen)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}

	if (pOpen->o_isdir) {
		open_free_dirsnap(pOpen);
	} else if ((pOpen->o_mode & O_ACCMODE) != O_RDONLY) {
		ext4_sync();
	}

	ipc_send(envid, 0, 0, 0);
}

void serve_remove(u_int envid, struct Fsreq_remove *rq) {
	int r = ext4_remove(rq->req_path);
	if (r == 0) {
		ext4_sync();
	}
	ipc_send(envid, r, 0, 0);
}

void serve_rename(u_int envid, struct Fsreq_rename *rq) {
	int r = ext4_rename(rq->req_oldpath, rq->req_newpath);
	if (r == 0) {
		ext4_sync();
	}
	ipc_send(envid, r, 0, 0);
}

void serve_dirty(u_int envid, struct Fsreq_dirty *rq) {
	struct Open *pOpen;
	int r;

	if ((r = open_lookup(envid, rq->req_fileid, &pOpen)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}
	if (pOpen->o_isdir) {
		ipc_send(envid, 0, 0, 0);
		return;
	}

	struct ext4_inode node;
	if ((r = ext4_read_inode(pOpen->o_ino, &node)) < 0) {
		ipc_send(envid, r, 0, 0);
		return;
	}

	u_int filebno = rq->req_offset / BY2BLK;
	u_int pblk = 0;
	if (ext4_map_block(pOpen->o_ino, &node, filebno, 0, &pblk) == 0 && pblk != 0) {
		struct Buf *b = bread(pblk);
		bdirty(b);
		brelse(b);
	}
	ipc_send(envid, 0, 0, 0);
}

void serve_sync(u_int envid) {
	ext4_sync();
	ipc_send(envid, 0, 0, 0);
}

void serve(void) {
	u_int req, whom, perm;
	for (;;) {
		perm = 0;
		req = ipc_recv(&whom, (void *)REQVA, &perm);

		if (!(perm & PTE_V)) {
			debugf("Invalid request from %08x: no argument page\n", whom);
			continue;
		}

		switch (req) {
		case FSREQ_OPEN:
			serve_open(whom, (struct Fsreq_open *)REQVA);
			break;
		case FSREQ_MAP:
			serve_map(whom, (struct Fsreq_map *)REQVA);
			break;
		case FSREQ_SET_SIZE:
			serve_set_size(whom, (struct Fsreq_set_size *)REQVA);
			break;
		case FSREQ_CLOSE:
			serve_close(whom, (struct Fsreq_close *)REQVA);
			break;
		case FSREQ_DIRTY:
			serve_dirty(whom, (struct Fsreq_dirty *)REQVA);
			break;
		case FSREQ_REMOVE:
			serve_remove(whom, (struct Fsreq_remove *)REQVA);
			break;
		case FSREQ_SYNC:
			serve_sync(whom);
			break;
		case FSREQ_RENAME:
			serve_rename(whom, (struct Fsreq_rename *)REQVA);
			break;
		default:
			debugf("Invalid request code %d from %08x\n", whom, req);
			break;
		}

		syscall_mem_unmap(0, (void *)REQVA);
	}
}

int main(void) {
	user_assert(sizeof(struct File) == BY2FILE);
	debugf("FS (ext4) is running\n");

	serve_init();
	ext4_init();

	serve();
	return 0;
}
