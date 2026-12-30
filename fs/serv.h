#ifndef _FS_SERV_H_
#define _FS_SERV_H_

#include <fs.h>
#include <lib.h>
#include <mmu.h>

#define BY2SECT 512                 /* Bytes per disk sector */
#define SECT2BLK (BY2BLK / BY2SECT) /* Sectors per 4KB block (8) */

/* ide.c */
void ide_read(u_int diskno, u_int secno, void *dst, u_int nsecs);
void ide_write(u_int diskno, u_int secno, void *src, u_int nsecs);

#endif
