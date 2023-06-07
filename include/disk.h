#ifndef _DISK_H_
#define _DISK_H_

#include <types.h>

void disk_init(void);

void disk_read_block(u_int block_id, void* buf);

void disk_write_block(u_int block_id, void* buf);

#endif