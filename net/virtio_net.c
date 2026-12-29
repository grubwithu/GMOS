#include "net.h"
#include <drivers/dev_disk.h>
#include <mmu.h>

#define NET_QNUM 16

#define VIRTIO_NET_F_MAC  5
#define VIRTIO_F_VERSION_1_HI 0 /* bit 32 -> bit 0 in FEATURES_SEL = 1 */

struct virtio_net_hdr_v1 {
	uint8_t  flags;
	uint8_t  gso_type;
	uint16_t hdr_len;
	uint16_t gso_size;
	uint16_t csum_start;
	uint16_t csum_offset;
	uint16_t num_buffers;
} __attribute__((packed));

_Static_assert(sizeof(struct virtio_net_hdr_v1) == 12, "virtio_net_hdr_v1 must be 12 bytes");

struct net_virtq_avail {
	uint16_t flags;
	uint16_t idx;
	uint16_t ring[NET_QNUM];
	uint16_t unused;
};

struct net_virtq_used {
	uint16_t flags;
	uint16_t idx;
	struct virtq_used_elem ring[NET_QNUM];
};

/* Dedicated virtual region inside net_serv for VirtIO-Net DMA rings & buffers */
#define VNET_RXQ_VA    0x18000000UL
#define VNET_TXQ_VA    0x18001000UL
#define VNET_RXBUF_VA  0x18010000UL /* 8 pages = 16 x 2048B RX buffers */
#define VNET_TXBUF_VA  0x18020000UL /* 8 pages = 16 x 2048B TX buffers */
#define VNET_SLOT_SZ   2048

static u_int mmio_base;

static struct virtq_desc *rx_desc;
static struct net_virtq_avail *rx_avail;
static struct net_virtq_used *rx_used;
static uint16_t rx_last_used;

static struct virtq_desc *tx_desc;
static struct net_virtq_avail *tx_avail;
static struct net_virtq_used *tx_used;
static uint16_t tx_last_used;
static char tx_free[NET_QNUM];

static inline void vnet_w32(u_int off, u_int val) {
	syscall_write_dev(&val, mmio_base + off, sizeof(u_int));
}

static inline u_int vnet_r32(u_int off) {
	u_int val = 0;
	syscall_read_dev(&val, mmio_base + off, sizeof(u_int));
	return val;
}

static inline u_int get_pa(u_long va) {
	u_int pte = 0;
	if (syscall_get_page_table_entry((u_int)va, &pte) == 0 && (pte & PTE_V)) {
		return ((pte << 2) & ~0xFFFU) | ((u_int)va & 0xFFFU);
	}
	user_panic("virtio_net: get_pa unmapped va 0x%08lx", va);
	return 0;
}

static inline u_char *rx_slot_va(int i) {
	return (u_char *)(VNET_RXBUF_VA + (u_long)i * VNET_SLOT_SZ);
}

static inline u_char *tx_slot_va(int i) {
	return (u_char *)(VNET_TXBUF_VA + (u_long)i * VNET_SLOT_SZ);
}

static void setup_queue(u_int qidx, u_long qpage_va,
			struct virtq_desc **out_desc,
			struct net_virtq_avail **out_avail,
			struct net_virtq_used **out_used) {
	vnet_w32(VIRTIO_MMIO_QUEUE_SEL, qidx);
	if (vnet_r32(VIRTIO_MMIO_QUEUE_READY)) {
		user_panic("virtio_net: queue %u already active", qidx);
	}
	u_int max = vnet_r32(VIRTIO_MMIO_QUEUE_NUM_MAX);
	if (max < NET_QNUM) {
		user_panic("virtio_net: queue %u max %u < %u", qidx, max, NET_QNUM);
	}

	panic_on(syscall_mem_alloc(0, (void *)qpage_va, PTE_U | PTE_R | PTE_W | PTE_D));
	memset((void *)qpage_va, 0, BY2PG);

	struct virtq_desc *desc = (struct virtq_desc *)qpage_va;
	struct net_virtq_avail *avail =
	    (struct net_virtq_avail *)(qpage_va + NET_QNUM * sizeof(struct virtq_desc));
	u_long used_va = ((u_long)avail + sizeof(struct net_virtq_avail) + 15UL) & ~15UL;
	struct net_virtq_used *used = (struct net_virtq_used *)used_va;

	vnet_w32(VIRTIO_MMIO_QUEUE_NUM, NET_QNUM);
	vnet_w32(VIRTIO_MMIO_QUEUE_DESC_LOW, get_pa((u_long)desc));
	vnet_w32(VIRTIO_MMIO_QUEUE_DESC_HIGH, 0);
	vnet_w32(VIRTIO_MMIO_DRIVER_DESC_LOW, get_pa((u_long)avail));
	vnet_w32(VIRTIO_MMIO_DRIVER_DESC_HIGH, 0);
	vnet_w32(VIRTIO_MMIO_DEVICE_DESC_LOW, get_pa((u_long)used));
	vnet_w32(VIRTIO_MMIO_DEVICE_DESC_HIGH, 0);
	vnet_w32(VIRTIO_MMIO_QUEUE_READY, 1);

	*out_desc = desc;
	*out_avail = avail;
	*out_used = used;
}

void virtio_net_init(void) {
	mmio_base = 0;
	for (u_int base = VIR_VIRIO_BEGIN; base < VIR_VIRIO_END; base += 0x1000U) {
		u_int magic = 0, ver = 0, devid = 0, vendor = 0;
		syscall_read_dev(&magic, base + VIRTIO_MMIO_MAGIC_VALUE, 4);
		syscall_read_dev(&ver, base + VIRTIO_MMIO_VERSION, 4);
		syscall_read_dev(&devid, base + VIRTIO_MMIO_DEVICE_ID, 4);
		syscall_read_dev(&vendor, base + VIRTIO_MMIO_VENDOR_ID, 4);
		if (magic == 0x74726976U && ver == 2 && devid == 1 && vendor == 0x554d4551U) {
			mmio_base = base;
			break;
		}
	}

	if (mmio_base == 0) {
		debugf("[net] WARNING: no virtio-net device found; loopback-only mode\n");
		net_cfg.link_up = 0;
		return;
	}

	u_int slot = (mmio_base - VIR_VIRIO_BEGIN) / 0x1000U;
	net_cfg.irq = 1 + slot;

	/* Reset and negotiate VirtIO 1.0 + VIRTIO_NET_F_MAC */
	u_int status = 0;
	vnet_w32(VIRTIO_MMIO_STATUS, 0);
	status |= VIRTIO_CONFIG_S_ACKNOWLEDGE;
	vnet_w32(VIRTIO_MMIO_STATUS, status);
	status |= VIRTIO_CONFIG_S_DRIVER;
	vnet_w32(VIRTIO_MMIO_STATUS, status);

	vnet_w32(VIRTIO_MMIO_DEVICE_FEATURES_SEL, 0);
	u_int feat_lo = vnet_r32(VIRTIO_MMIO_DEVICE_FEATURES);
	vnet_w32(VIRTIO_MMIO_DEVICE_FEATURES_SEL, 1);
	u_int feat_hi = vnet_r32(VIRTIO_MMIO_DEVICE_FEATURES);

	u_int drv_lo = feat_lo & (1U << VIRTIO_NET_F_MAC);
	u_int drv_hi = feat_hi & (1U << VIRTIO_F_VERSION_1_HI);

	vnet_w32(VIRTIO_MMIO_DRIVER_FEATURES_SEL, 0);
	vnet_w32(VIRTIO_MMIO_DRIVER_FEATURES, drv_lo);
	vnet_w32(VIRTIO_MMIO_DRIVER_FEATURES_SEL, 1);
	vnet_w32(VIRTIO_MMIO_DRIVER_FEATURES, drv_hi);

	status |= VIRTIO_CONFIG_S_FEATURES_OK;
	vnet_w32(VIRTIO_MMIO_STATUS, status);
	if (!(vnet_r32(VIRTIO_MMIO_STATUS) & VIRTIO_CONFIG_S_FEATURES_OK)) {
		user_panic("virtio_net: FEATURES_OK rejected");
	}

	/* Read 6-byte hardware MAC address from VIRTIO_MMIO_CONFIG */
	syscall_read_dev(net_cfg.mac, mmio_base + VIRTIO_MMIO_CONFIG, ETH_ALEN);

	/* Allocate RX & TX DMA buffer pages (8 pages = 32 KiB each) */
	for (int p = 0; p < 8; p++) {
		panic_on(syscall_mem_alloc(0, (void *)(VNET_RXBUF_VA + (u_long)p * BY2PG),
					   PTE_U | PTE_R | PTE_W | PTE_D));
		panic_on(syscall_mem_alloc(0, (void *)(VNET_TXBUF_VA + (u_long)p * BY2PG),
					   PTE_U | PTE_R | PTE_W | PTE_D));
	}

	setup_queue(0, VNET_RXQ_VA, &rx_desc, &rx_avail, &rx_used);
	setup_queue(1, VNET_TXQ_VA, &tx_desc, &tx_avail, &tx_used);
	rx_last_used = 0;
	tx_last_used = 0;

	/* Pre-populate all 16 RX descriptors into RX avail ring */
	for (int i = 0; i < NET_QNUM; i++) {
		rx_desc[i].addr_lo = get_pa((u_long)rx_slot_va(i));
		rx_desc[i].addr_hi = 0;
		rx_desc[i].len = VNET_SLOT_SZ;
		rx_desc[i].flags = VRING_DESC_F_WRITE;
		rx_desc[i].next = 0;
		rx_avail->ring[i] = (uint16_t)i;
	}
	__sync_synchronize();
	rx_avail->idx = NET_QNUM;
	__sync_synchronize();

	for (int i = 0; i < NET_QNUM; i++) {
		tx_free[i] = 1;
	}

	status |= VIRTIO_CONFIG_S_DRIVER_OK;
	vnet_w32(VIRTIO_MMIO_STATUS, status);

	/* Register PLIC IRQ and kick RX queue */
	panic_on(syscall_irq_register(net_cfg.irq));
	vnet_w32(VIRTIO_MMIO_QUEUE_NOTIFY, 0);
	net_cfg.link_up = 1;

	debugf("[net] virtio-net @ 0x%08x (IRQ %u) MAC %02x:%02x:%02x:%02x:%02x:%02x\n",
	       mmio_base, net_cfg.irq,
	       net_cfg.mac[0], net_cfg.mac[1], net_cfg.mac[2],
	       net_cfg.mac[3], net_cfg.mac[4], net_cfg.mac[5]);
}

static void reclaim_tx(void) {
	__sync_synchronize();
	while (tx_last_used != tx_used->idx) {
		u_int id = tx_used->ring[tx_last_used % NET_QNUM].id;
		if (id < NET_QNUM) {
			tx_free[id] = 1;
		}
		tx_last_used++;
	}
}

void virtio_net_poll_rx(void) {
	if (!net_cfg.link_up) {
		return;
	}
	u_int isr = vnet_r32(VIRTIO_MMIO_INTERRUPT_STATUS);
	if (isr != 0) {
		vnet_w32(VIRTIO_MMIO_INTERRUPT_ACK, isr);
	}
	reclaim_tx();

	__sync_synchronize();
	int reposted = 0;
	while (rx_last_used != rx_used->idx) {
		struct virtq_used_elem elem = rx_used->ring[rx_last_used % NET_QNUM];
		rx_last_used++;

		u_int id = elem.id;
		u_int total_len = elem.len;
		if (id < NET_QNUM && total_len > sizeof(struct virtio_net_hdr_v1)) {
			u_int frame_len = total_len - sizeof(struct virtio_net_hdr_v1);
			if (frame_len <= PKT_BUF_SIZE - PKT_HEADROOM) {
				struct PktBuf *pkt = pkt_alloc();
				if (pkt) {
					u_char *dst = pkt_put(pkt, frame_len);
					memcpy(dst, rx_slot_va((int)id) + sizeof(struct virtio_net_hdr_v1),
					       frame_len);
					net_cfg.rx_pkts++;
					net_cfg.rx_bytes += frame_len;
					eth_input(pkt);
				}
			}
		}

		/* Recycle RX descriptor back to avail ring */
		rx_desc[id].len = VNET_SLOT_SZ;
		rx_desc[id].flags = VRING_DESC_F_WRITE;
		rx_avail->ring[rx_avail->idx % NET_QNUM] = (uint16_t)id;
		__sync_synchronize();
		rx_avail->idx++;
		reposted = 1;
	}

	if (reposted) {
		__sync_synchronize();
		vnet_w32(VIRTIO_MMIO_QUEUE_NOTIFY, 0);
	}
}

int virtio_net_tx(struct PktBuf *pkt) {
	if (!net_cfg.link_up) {
		pkt_free(pkt);
		return -E_INVAL;
	}

	reclaim_tx();
	int slot = -1;
	for (int tries = 0; tries < 1000; tries++) {
		for (int i = 0; i < NET_QNUM; i++) {
			if (tx_free[i]) {
				slot = i;
				break;
			}
		}
		if (slot >= 0) {
			break;
		}
		reclaim_tx();
	}
	if (slot < 0) {
		pkt_free(pkt);
		return -E_NO_MEM;
	}

	tx_free[slot] = 0;
	u_char *dma = tx_slot_va(slot);
	memset(dma, 0, sizeof(struct virtio_net_hdr_v1));

	u_int frame_len = pkt->len;
	if (frame_len > VNET_SLOT_SZ - sizeof(struct virtio_net_hdr_v1)) {
		frame_len = VNET_SLOT_SZ - sizeof(struct virtio_net_hdr_v1);
	}
	memcpy(dma + sizeof(struct virtio_net_hdr_v1), pkt->data, frame_len);
	/* Pad Ethernet frames shorter than 60 bytes */
	if (frame_len < 60) {
		memset(dma + sizeof(struct virtio_net_hdr_v1) + frame_len, 0, 60 - frame_len);
		frame_len = 60;
	}

	tx_desc[slot].addr_lo = get_pa((u_long)dma);
	tx_desc[slot].addr_hi = 0;
	tx_desc[slot].len = sizeof(struct virtio_net_hdr_v1) + frame_len;
	tx_desc[slot].flags = 0;
	tx_desc[slot].next = 0;

	tx_avail->ring[tx_avail->idx % NET_QNUM] = (uint16_t)slot;
	__sync_synchronize();
	tx_avail->idx++;
	__sync_synchronize();

	vnet_w32(VIRTIO_MMIO_QUEUE_NOTIFY, 1);
	net_cfg.tx_pkts++;
	net_cfg.tx_bytes += pkt->len;

	pkt_free(pkt);
	return 0;
}
