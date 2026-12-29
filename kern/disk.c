#include <disk.h>
#include <drivers/dev_disk.h>
#include <pmap.h>
#include <printk.h>

#define R(r) ((volatile u_int*)(0x10008000UL + r))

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

    char* buffer;
    struct virtio_blk_req blkreq;
    char status;
} disk;

static void print_disk_config() {
    struct virtio_blk_config* config = R(VIRTIO_MMIO_CONFIG);
    printk("[VirtIO-blk config]\n");
    printk("\tcapacity: %d blocks\n", (u_int)config->capacity);
    printk("\tsize_max: %d\n", config->size_max);
    printk("\tseg_max:  %d\n", config->seg_max);
    printk("\tblk_size: %d\n", config->blk_size);
    printk("[VirtIO-blk config END]\n");
}


void disk_init(void) {
    printk("Init virtIO block device...\n");
    u_int status = 0;
    if (*R(VIRTIO_MMIO_MAGIC_VALUE) != 0x74726976 ||
        *R(VIRTIO_MMIO_VERSION) != 2 || *R(VIRTIO_MMIO_DEVICE_ID) != 2 ||
        *R(VIRTIO_MMIO_VENDOR_ID) != 0x554d4551) {
        panic("could not find virtio disk");
    }
    // reset device
    *R(VIRTIO_MMIO_STATUS) = status;

    // set ACKNOWLEDGE status bit
    status |= VIRTIO_CONFIG_S_ACKNOWLEDGE;
    *R(VIRTIO_MMIO_STATUS) = status;

    // set DRIVER status bit
    status |= VIRTIO_CONFIG_S_DRIVER;
    *R(VIRTIO_MMIO_STATUS) = status;

    // gmos is 32 bit operating system, so set the sel to 0
    // before reading writing features
    *R(VIRTIO_MMIO_DEVICE_FEATURES_SEL) = 0;
    u_int features = *R(VIRTIO_MMIO_DEVICE_FEATURES);
    features &= ~(1 << VIRTIO_BLK_F_RO);
    features &= ~(1 << VIRTIO_BLK_F_SCSI);
    features &= ~(1 << VIRTIO_BLK_F_CONFIG_WCE);
    features &= ~(1 << VIRTIO_BLK_F_MQ);
    features &= ~(1 << VIRTIO_F_ANY_LAYOUT);
    features &= ~(1 << VIRTIO_RING_F_EVENT_IDX);
    features &= ~(1 << VIRTIO_RING_F_INDIRECT_DESC);
    features |= (1 << VIRTIO_BLK_F_SIZE_MAX);
    *R(VIRTIO_MMIO_DRIVER_FEATURES_SEL) = 0;
    *R(VIRTIO_MMIO_DRIVER_FEATURES) = features;

    status |= VIRTIO_CONFIG_S_FEATURES_OK;
    *R(VIRTIO_MMIO_STATUS) = status;
    // re-read status to ensure FEATURES_OK is set.
    status = *R(VIRTIO_MMIO_STATUS);
    if (!(status & VIRTIO_CONFIG_S_FEATURES_OK)) {
        panic("virtio disk FEATURES_OK unset");
    }

    // initialize queue 0.
    *R(VIRTIO_MMIO_QUEUE_SEL) = 0;

    // ensure queue 0 is not in use.
    if (*R(VIRTIO_MMIO_QUEUE_READY)) {
        panic("virtio disk should not be ready");
    }

    u_int max = *R(VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (max == 0) {
        panic("virtio disk has no queue 0");
    }
    if (max < NUM) {
        panic("virtio disk max queue too short");
    }

    // allocate and zero queue memory.
    struct Page* page;
    // try(page_alloc(&page));
    // disk.used = page2kva(page);
    // memset(disk.used, 0, BY2PG);
    panic_on(page_alloc(&page));
    disk.desc = page2kva(page);
    disk.avail = (void*)disk.desc + NUM * sizeof(struct virtq_desc); 
    disk.used = (void*)disk.avail + sizeof(struct virtq_avail) + (sizeof(struct virtq_avail)) % 4;
    memset(disk.desc, 0, BY2PG);
    
    panic_on(page_alloc(&page));
    disk.buffer = page2kva(page);

    // set queue size.
    *R(VIRTIO_MMIO_QUEUE_NUM) = NUM;

    // write physical addresses.
    *R(VIRTIO_MMIO_QUEUE_DESC_LOW) = (u_int)disk.desc;
    *R(VIRTIO_MMIO_QUEUE_DESC_HIGH) = 0;
    *R(VIRTIO_MMIO_DRIVER_DESC_LOW) = (u_int)disk.avail;
    *R(VIRTIO_MMIO_DRIVER_DESC_HIGH) = 0;
    *R(VIRTIO_MMIO_DEVICE_DESC_LOW) = (u_int)disk.used;
    *R(VIRTIO_MMIO_DEVICE_DESC_HIGH) = 0;

    // queue is ready.
    *R(VIRTIO_MMIO_QUEUE_READY) = 0x1;

    // all NUM descriptors start out unused.
    for (int i = 0; i < NUM; i++) {
        disk.free[i] = 1;
    }
    // tell device we're completely ready.
    status |= VIRTIO_CONFIG_S_DRIVER_OK;
    *R(VIRTIO_MMIO_STATUS) = status;

    print_disk_config();
    
}


void disk_read_block(u_int block_id, void* buf) {
    // first table: block request
    disk.blkreq.type = VIRTIO_BLK_T_IN;
    disk.blkreq.sector = block_id;
    disk.blkreq.reserved = 0;
    disk.desc[0].addr_lo = &disk.blkreq;
    disk.desc[0].len = sizeof(disk.blkreq);
    disk.desc[0].flags = VRING_DESC_F_NEXT;
    disk.desc[0].next = 1;
    // second table: write buffer
    disk.desc[1].addr_lo = disk.buffer;
    disk.desc[1].len = BY2SECT;
    disk.desc[1].flags = VRING_DESC_F_WRITE | VRING_DESC_F_NEXT;
    disk.desc[1].next = 2;
    // third table: status
    disk.status = 0xff;
    disk.desc[2].addr_lo = &disk.status;
    disk.desc[2].len = sizeof(disk.status);
    disk.desc[2].flags = VRING_DESC_F_WRITE;
    disk.desc[2].next = 0;

    disk.avail->ring[disk.avail->idx % NUM] = 0;

    __sync_synchronize();

    disk.avail->idx += 1;

    __sync_synchronize();

    u_int temp = disk.status;

    *R(VIRTIO_MMIO_QUEUE_NOTIFY) = 0;

    while (temp == disk.status);

    memcpy(buf, disk.buffer, BY2SECT);
}

void disk_write_block(u_int block_id, void* buf) {
    // first table: block request
    disk.blkreq.type = VIRTIO_BLK_T_OUT;
    disk.blkreq.sector = block_id;
    disk.blkreq.reserved = 0;
    disk.desc[0].addr_lo = &disk.blkreq;
    disk.desc[0].len = sizeof(disk.blkreq);
    disk.desc[0].flags = VRING_DESC_F_NEXT;
    disk.desc[0].next = 1;
    // second table: write buffer
    memcpy(disk.buffer, buf, BY2SECT);
    disk.desc[1].addr_lo = disk.buffer;
    disk.desc[1].len = BY2SECT;
    disk.desc[1].flags = VRING_DESC_F_NEXT;
    disk.desc[1].next = 2;
    // third table: status
    disk.status = 0xff;
    disk.desc[2].addr_lo = &disk.status;
    disk.desc[2].len = sizeof(disk.status);
    disk.desc[2].flags = VRING_DESC_F_WRITE;
    disk.desc[2].next = 0;

    disk.avail->ring[disk.avail->idx % NUM] = 0;

    __sync_synchronize();

    disk.avail->idx += 1;

    __sync_synchronize();

    u_int temp = disk.status;

    *R(VIRTIO_MMIO_QUEUE_NOTIFY) = 0;

    while (temp == disk.status);
}