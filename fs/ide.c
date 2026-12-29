/*
 * operations on IDE disk.
 */

#include <drivers/dev_disk.h>
#include <lib.h>
#include <mmu.h>

#include "serv.h"

#define R(r) ((volatile u_int)(0xA0008000UL + r))

static struct disk {
    // a set (not a ring) of DMA descriptors, with which the
    // driver tells the device where to read and write individual
    // disk operations. there are NUM descriptors.
    // most commands consist of a "chain" (a linked list) of a couple of
    // these descriptors.
    struct virtq_desc* desc;

    // a ring in which the driver writes descriptor numbers
    // that the driver would like the device to process.  it only
    // includes the head descriptor of each chain. the ring has
    // NUM elements.
    struct virtq_avail* avail;

    // a ring in which the device writes descriptor numbers that
    // the device has finished processing (just the head of each chain).
    // there are NUM used ring entries.
    struct virtq_used* used;

    // our own book-keeping.
    char free[NUM];     // is a descriptor free?
    uint16_t used_idx;  // we've looked this far in used[2..NUM].

    char buffer[BY2SECT] __attribute__((aligned(BY2SECT)));
    struct virtio_blk_req blkreq __attribute__((aligned(16)));
    char status;

    u_int valid_tag;
} disk;

inline static void WRITE32(u_int value, u_int addr) {
    syscall_write_dev(&value, addr, sizeof(u_int));
}

inline static u_int READ32(u_int addr) {
    u_int temp;
    syscall_read_dev(&temp, addr, sizeof(u_int));
    return temp;
}

inline static u_int get_pa(u_int va) {
    u_int pte;
    syscall_get_page_table_entry(va, &pte);
    if (pte) {
        // debugf("get_pa: %08X to %08X\n", va, ((pte << 2) & ~0xFFF) | (va & 0xFFF));
        return ((pte << 2) & ~0xFFF) | (va & 0xFFF);
    } else {
        return 0;
    }
}

static void print_disk_config() {
    struct virtio_blk_config config;
    syscall_read_dev(&config, R(VIRTIO_MMIO_CONFIG), sizeof(config));
    debugf("[VirtIO-blk config]\n");
    debugf("\tcapacity: %d blocks\n", (u_int)config.capacity);
    debugf("\tsize_max: %d\n", config.size_max);
    debugf("\tseg_max:  %d\n", config.seg_max);
    debugf("\tblk_size: %d\n", config.blk_size);
    debugf("[VirtIO-blk config END]\n");
}

void disk_init(void) {
    debugf("Init virtIO block device...\n");
    u_int status = 0;
    u_int magic_value, version, device_id, vendor_id;
    magic_value = READ32(R(VIRTIO_MMIO_MAGIC_VALUE));
    version = READ32(R(VIRTIO_MMIO_VERSION));
    device_id = READ32(R(VIRTIO_MMIO_DEVICE_ID));
    vendor_id = READ32(R(VIRTIO_MMIO_VENDOR_ID));
    if (magic_value != 0x74726976 || version != 2 || device_id != 2 ||
        vendor_id != 0x554d4551) {
        user_panic("could not find virtio disk");
    }
    // reset device
    WRITE32(status, R(VIRTIO_MMIO_STATUS));

    // set ACKNOWLEDGE status bit
    status |= VIRTIO_CONFIG_S_ACKNOWLEDGE;
    WRITE32(status, R(VIRTIO_MMIO_STATUS));

    // set DRIVER status bit
    status |= VIRTIO_CONFIG_S_DRIVER;
    WRITE32(status, R(VIRTIO_MMIO_STATUS));
    // gmos is 32 bit operating system, so set the sel to 0
    // before reading writing features
    WRITE32(0, R(VIRTIO_MMIO_DEVICE_FEATURES_SEL));
    u_int features = READ32(R(VIRTIO_MMIO_DEVICE_FEATURES));
    features &= ~(1 << VIRTIO_BLK_F_RO);
    features &= ~(1 << VIRTIO_BLK_F_SCSI);
    features &= ~(1 << VIRTIO_BLK_F_CONFIG_WCE);
    features &= ~(1 << VIRTIO_BLK_F_MQ);
    features &= ~(1 << VIRTIO_F_ANY_LAYOUT);
    features &= ~(1 << VIRTIO_RING_F_EVENT_IDX);
    features &= ~(1 << VIRTIO_RING_F_INDIRECT_DESC);
    features |= (1 << VIRTIO_BLK_F_SIZE_MAX);
    WRITE32(0, R(VIRTIO_MMIO_DRIVER_FEATURES_SEL));
    WRITE32(features, R(VIRTIO_MMIO_DRIVER_FEATURES));

    status |= VIRTIO_CONFIG_S_FEATURES_OK;
    WRITE32(status, R(VIRTIO_MMIO_STATUS));
    // re-read status to ensure FEATURES_OK is set.
    status = READ32(R(VIRTIO_MMIO_STATUS));
    if (!(status & VIRTIO_CONFIG_S_FEATURES_OK)) {
        user_panic("virtio disk FEATURES_OK unset");
    }

    // initialize queue 0.
    WRITE32(0, R(VIRTIO_MMIO_QUEUE_SEL));

    // ensure queue 0 is not in use.
    if (READ32(R(VIRTIO_MMIO_QUEUE_READY))) {
        user_panic("virtio disk should not be ready");
    }

    u_int max = READ32(R(VIRTIO_MMIO_QUEUE_NUM_MAX));
    if (max == 0) {
        user_panic("virtio disk has no queue 0");
    }
    if (max < NUM) {
        user_panic("virtio disk max queue too short");
    }

    // 随便给环分配一个页
    disk.desc = 0x11451419 & ~0xFFF;
    disk.avail = (void*)disk.desc + NUM * sizeof(struct virtq_desc);
    disk.used = (void*)disk.avail + sizeof(struct virtq_avail) +
                (sizeof(struct virtq_avail)) % 4;
    panic_on(syscall_mem_alloc(0, disk.desc, PTE_U | PTE_R | PTE_W));
    memset(disk.desc, 0, BY2PG);

    // set queue size.
    WRITE32(NUM, R(VIRTIO_MMIO_QUEUE_NUM));

    // write physical addresses.
    WRITE32(get_pa(disk.desc), R(VIRTIO_MMIO_QUEUE_DESC_LOW));
    WRITE32(0, R(VIRTIO_MMIO_QUEUE_DESC_HIGH));
    WRITE32(get_pa(disk.avail), R(VIRTIO_MMIO_DRIVER_DESC_LOW));
    WRITE32(0, R(VIRTIO_MMIO_DRIVER_DESC_HIGH));
    WRITE32(get_pa(disk.used), R(VIRTIO_MMIO_DEVICE_DESC_LOW));
    WRITE32(0, R(VIRTIO_MMIO_DEVICE_DESC_HIGH));

    // queue is ready.
    WRITE32(0x1, R(VIRTIO_MMIO_QUEUE_READY));
    // all NUM descriptors start out unused.
    for (int i = 0; i < NUM; i++) {
        disk.free[i] = 1;
    }
    // tell device we're completely ready.
    status |= VIRTIO_CONFIG_S_DRIVER_OK;
    WRITE32(status, R(VIRTIO_MMIO_STATUS));

    print_disk_config();
}

// Overview:
//  read data from IDE disk. First issue a read request through
//  disk register and then copy data from disk buffer
//  (512 bytes, a sector) to destination array.
//
// Parameters:
//  diskno: disk number.
//  secno: start sector number.
//  dst: destination for data read from IDE disk.
//  nsecs: the number of sectors to read.
//
// Post-Condition:
//  Panic if any error occurs. (you may want to use 'panic_on')
void ide_read(u_int diskno, u_int secno, void* dst, u_int nsecs) {
    if (disk.valid_tag == 0) {
        disk_init();
        disk.valid_tag = 1;
    }
    u_int begin = secno * BY2SECT;
    u_int end = begin + nsecs * BY2SECT;
    for (u_int i = begin; i < end; i += BY2SECT) {
        // first table: block request
        disk.blkreq.type = VIRTIO_BLK_T_IN;
        disk.blkreq.sector = i / BY2SECT;
        disk.blkreq.reserved = 0;
        disk.desc[0].addr_lo = get_pa(&disk.blkreq);
        disk.desc[0].len = sizeof(disk.blkreq);
        disk.desc[0].flags = VRING_DESC_F_NEXT;
        disk.desc[0].next = 1;
        // second table: write buffer
        disk.desc[1].addr_lo = get_pa(disk.buffer);
        disk.desc[1].len = BY2SECT;
        disk.desc[1].flags = VRING_DESC_F_WRITE | VRING_DESC_F_NEXT;
        disk.desc[1].next = 2;
        // third table: status
        disk.status = 0xff;
        disk.desc[2].addr_lo = get_pa(&disk.status);
        disk.desc[2].len = sizeof(disk.status);
        disk.desc[2].flags = VRING_DESC_F_WRITE;
        disk.desc[2].next = 0;

        disk.avail->ring[disk.avail->idx % NUM] = 0;
        __sync_synchronize();

        disk.avail->idx += 1;
        __sync_synchronize();

        u_int temp = disk.status;

        WRITE32(0, R(VIRTIO_MMIO_QUEUE_NOTIFY));

        while (temp == disk.status);

        if (disk.status != 0) {
            user_panic("Read disk fault, status: %d\n", disk.status);
        } else {
            memcpy(dst + i - begin, disk.buffer, BY2SECT);
        }
    }
}

// Overview:
//  write data to IDE disk.
//
// Parameters:
//  diskno: disk number.
//  secno: start sector number.
//  src: the source data to write into IDE disk.
//  nsecs: the number of sectors to write.
//
// Post-Condition:
//  Panic if any error occurs.
void ide_write(u_int diskno, u_int secno, void* src, u_int nsecs) {
    if (disk.valid_tag == 0) {
        disk_init();
        disk.valid_tag = 1;
    }
    u_int begin = secno * BY2SECT;
    u_int end = begin + nsecs * BY2SECT;

    for (u_int i = begin; i < end; i += BY2SECT) {
        // first table: block request
        disk.blkreq.type = VIRTIO_BLK_T_OUT;
        disk.blkreq.sector = i / BY2SECT;
        disk.blkreq.reserved = 0;
        disk.desc[0].addr_lo = get_pa(&disk.blkreq);
        disk.desc[0].len = sizeof(disk.blkreq);
        disk.desc[0].flags = VRING_DESC_F_NEXT;
        disk.desc[0].next = 1;
        // second table: write buffer
        memcpy(disk.buffer, src + i - begin, BY2SECT);
        disk.desc[1].addr_lo = get_pa(disk.buffer);
        disk.desc[1].len = BY2SECT;
        disk.desc[1].flags = VRING_DESC_F_NEXT;
        disk.desc[1].next = 2;
        // third table: status
        disk.status = 0xff;
        disk.desc[2].addr_lo = get_pa(&disk.status);
        disk.desc[2].len = sizeof(disk.status);
        disk.desc[2].flags = VRING_DESC_F_WRITE;
        disk.desc[2].next = 0;

        disk.avail->ring[disk.avail->idx % NUM] = 0;
        __sync_synchronize();

        disk.avail->idx += 1;
        __sync_synchronize();

        u_int temp = disk.status;

        WRITE32(0, R(VIRTIO_MMIO_QUEUE_NOTIFY));

        while (temp == disk.status);

        if (disk.status != 0) {
            user_panic("Write disk fault, status: %d\n", disk.status);
        } 
    }
}
