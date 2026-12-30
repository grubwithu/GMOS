/*
 * Operations on VirtIO-MMIO block device (upgraded to 4KB block DMA for EL03 ext4).
 */

#include <drivers/dev_disk.h>
#include <lib.h>
#include <mmu.h>

#include "serv.h"

#define R(r) ((volatile u_int)(0xA0008000UL + (r)))

static struct disk {
	struct virtq_desc *desc;
	struct virtq_avail *avail;
	struct virtq_used *used;

	char free[NUM];
	uint16_t used_idx;

	// Page-aligned 4 KiB DMA buffer so an entire 4 KiB ext4 block (8 sectors)
	// sits within a single contiguous physical page and transfers in 1 VirtIO request.
	char buffer[BY2PG] __attribute__((aligned(BY2PG)));
	struct virtio_blk_req blkreq __attribute__((aligned(16)));
	volatile u_char status;

	u_int valid_tag;
} disk;

static inline void WRITE32(u_int value, u_int addr) {
	syscall_write_dev(&value, addr, sizeof(u_int));
}

static inline u_int READ32(u_int addr) {
	u_int temp;
	syscall_read_dev(&temp, addr, sizeof(u_int));
	return temp;
}

static inline u_int get_pa(u_int va) {
	u_int pte;
	if (syscall_get_page_table_entry(va, &pte) == 0 && (pte & PTE_V)) {
		return ((pte << 2) & ~0xFFFU) | (va & 0xFFFU);
	}
	return 0;
}

static void print_disk_config(void) {
	struct virtio_blk_config config;
	syscall_read_dev(&config, R(VIRTIO_MMIO_CONFIG), sizeof(config));
	debugf("[VirtIO-blk config]\n");
	debugf("\tcapacity: %d sectors (%d KiB)\n", (u_int)config.capacity,
	       (u_int)(config.capacity / 2));
	debugf("\tblk_size: %d\n", config.blk_size);
	debugf("[VirtIO-blk config END]\n");
}

void disk_init(void) {
	debugf("Init virtIO block device (4KB block DMA)...\n");
	u_int status = 0;
	u_int magic_value = READ32(R(VIRTIO_MMIO_MAGIC_VALUE));
	u_int version = READ32(R(VIRTIO_MMIO_VERSION));
	u_int device_id = READ32(R(VIRTIO_MMIO_DEVICE_ID));
	u_int vendor_id = READ32(R(VIRTIO_MMIO_VENDOR_ID));
	if (magic_value != 0x74726976 || version != 2 || device_id != 2 ||
	    vendor_id != 0x554d4551) {
		user_panic("could not find virtio disk");
	}

	WRITE32(status, R(VIRTIO_MMIO_STATUS));

	status |= VIRTIO_CONFIG_S_ACKNOWLEDGE;
	WRITE32(status, R(VIRTIO_MMIO_STATUS));

	status |= VIRTIO_CONFIG_S_DRIVER;
	WRITE32(status, R(VIRTIO_MMIO_STATUS));

	WRITE32(0, R(VIRTIO_MMIO_DEVICE_FEATURES_SEL));
	u_int features = READ32(R(VIRTIO_MMIO_DEVICE_FEATURES));
	features &= ~(1U << VIRTIO_BLK_F_RO);
	features &= ~(1U << VIRTIO_BLK_F_SCSI);
	features &= ~(1U << VIRTIO_BLK_F_CONFIG_WCE);
	features &= ~(1U << VIRTIO_BLK_F_MQ);
	features &= ~(1U << VIRTIO_F_ANY_LAYOUT);
	features &= ~(1U << VIRTIO_RING_F_EVENT_IDX);
	features &= ~(1U << VIRTIO_RING_F_INDIRECT_DESC);
	features |= (1U << VIRTIO_BLK_F_SIZE_MAX);
	WRITE32(0, R(VIRTIO_MMIO_DRIVER_FEATURES_SEL));
	WRITE32(features, R(VIRTIO_MMIO_DRIVER_FEATURES));

	status |= VIRTIO_CONFIG_S_FEATURES_OK;
	WRITE32(status, R(VIRTIO_MMIO_STATUS));
	status = READ32(R(VIRTIO_MMIO_STATUS));
	if (!(status & VIRTIO_CONFIG_S_FEATURES_OK)) {
		user_panic("virtio disk FEATURES_OK unset");
	}

	WRITE32(0, R(VIRTIO_MMIO_QUEUE_SEL));
	if (READ32(R(VIRTIO_MMIO_QUEUE_READY))) {
		user_panic("virtio disk should not be ready");
	}

	u_int max = READ32(R(VIRTIO_MMIO_QUEUE_NUM_MAX));
	if (max == 0 || max < NUM) {
		user_panic("virtio disk max queue too short");
	}

	disk.desc = (struct virtq_desc *)(0x0FFE0000UL);
	disk.avail = (struct virtq_avail *)((u_char *)disk.desc + NUM * sizeof(struct virtq_desc));
	disk.used = (struct virtq_used *)(((u_long)disk.avail + sizeof(struct virtq_avail) + 3UL) & ~3UL);
	panic_on(syscall_mem_alloc(0, disk.desc, PTE_U | PTE_R | PTE_W | PTE_D));
	memset(disk.desc, 0, BY2PG);

	WRITE32(NUM, R(VIRTIO_MMIO_QUEUE_NUM));
	WRITE32(get_pa((u_int)disk.desc), R(VIRTIO_MMIO_QUEUE_DESC_LOW));
	WRITE32(0, R(VIRTIO_MMIO_QUEUE_DESC_HIGH));
	WRITE32(get_pa((u_int)disk.avail), R(VIRTIO_MMIO_DRIVER_DESC_LOW));
	WRITE32(0, R(VIRTIO_MMIO_DRIVER_DESC_HIGH));
	WRITE32(get_pa((u_int)disk.used), R(VIRTIO_MMIO_DEVICE_DESC_LOW));
	WRITE32(0, R(VIRTIO_MMIO_DEVICE_DESC_HIGH));

	WRITE32(0x1, R(VIRTIO_MMIO_QUEUE_READY));
	for (int i = 0; i < NUM; i++) {
		disk.free[i] = 1;
	}

	status |= VIRTIO_CONFIG_S_DRIVER_OK;
	WRITE32(status, R(VIRTIO_MMIO_STATUS));

	print_disk_config();
}

static void virtio_blk_xfer(u_int type, u_int secno, u_int nsecs) {
	disk.blkreq.type = type;
	disk.blkreq.reserved = 0;
	disk.blkreq.sector = secno;

	disk.desc[0].addr_lo = get_pa((u_int)&disk.blkreq);
	disk.desc[0].addr_hi = 0;
	disk.desc[0].len = sizeof(disk.blkreq);
	disk.desc[0].flags = VRING_DESC_F_NEXT;
	disk.desc[0].next = 1;

	disk.desc[1].addr_lo = get_pa((u_int)disk.buffer);
	disk.desc[1].addr_hi = 0;
	disk.desc[1].len = nsecs * BY2SECT;
	disk.desc[1].flags = ((type == VIRTIO_BLK_T_IN) ? VRING_DESC_F_WRITE : 0) | VRING_DESC_F_NEXT;
	disk.desc[1].next = 2;

	disk.status = 0xff;
	disk.desc[2].addr_lo = get_pa((u_int)&disk.status);
	disk.desc[2].addr_hi = 0;
	disk.desc[2].len = sizeof(disk.status);
	disk.desc[2].flags = VRING_DESC_F_WRITE;
	disk.desc[2].next = 0;

	disk.avail->ring[disk.avail->idx % NUM] = 0;
	__sync_synchronize();
	disk.avail->idx += 1;
	__sync_synchronize();

	WRITE32(0, R(VIRTIO_MMIO_QUEUE_NOTIFY));

	while (disk.status == 0xff) {
	}

	if (disk.status != 0) {
		user_panic("VirtIO disk %s fault at sector %u, status=%d\n",
			   (type == VIRTIO_BLK_T_IN) ? "read" : "write", secno, disk.status);
	}
}

void ide_read(u_int diskno, u_int secno, void *dst, u_int nsecs) {
	(void)diskno;
	if (disk.valid_tag == 0) {
		disk_init();
		disk.valid_tag = 1;
	}
	/* Transfer 'nsecs' sectors into 'dst' in batches of up to SECT2BLK (8 sectors = 4 KiB)
	 * per virtio_blk_xfer(VIRTIO_BLK_T_IN, secno, chunk) call using page-aligned disk.buffer.
	 * Hint: Refer to ide_write() below.
	 */
	/* Exercise EL3.1: Your code here. (1/2) */
	(void)secno;
	(void)dst;
	(void)nsecs;
	user_panic("Exercise EL3.1 (1/2) not implemented");
}

void ide_write(u_int diskno, u_int secno, void *src, u_int nsecs) {
	(void)diskno;
	if (disk.valid_tag == 0) {
		disk_init();
		disk.valid_tag = 1;
	}
	const u_char *in = (const u_char *)src;
	while (nsecs > 0) {
		u_int chunk = (nsecs >= SECT2BLK) ? SECT2BLK : nsecs;
		memcpy(disk.buffer, in, chunk * BY2SECT);
		virtio_blk_xfer(VIRTIO_BLK_T_OUT, secno, chunk);
		in += chunk * BY2SECT;
		secno += chunk;
		nsecs -= chunk;
	}
}
