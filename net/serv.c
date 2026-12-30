/*
 * Microkernel Network Stack Server (net_serv, envs[2]) - EL05
 * Multiplexes VirtIO-Net PLIC interrupts, 10ms protocol timers, and client Socket IPC.
 */

#include "net.h"
#include <env.h>
#include <mmu.h>

#define REQVA         0x0ffff000UL
#define WAIT_BASE_VA  0x40000000UL
#define MAX_WAITERS   32

struct NetConfig net_cfg;

struct DeferredWaiter {
	int   used;
	u_int envid;
};

static struct DeferredWaiter waiters[MAX_WAITERS];

uint64_t net_time_usec(void) {
	u_int lo, hi1, hi2;
	do {
		asm volatile("rdtimeh %0" : "=r"(hi1));
		asm volatile("rdtime %0"  : "=r"(lo));
		asm volatile("rdtimeh %0" : "=r"(hi2));
	} while (hi1 != hi2);
	/* QEMU virt timebase is 10 MHz (10 cycles per microsecond) */
	return ((((uint64_t)hi1 << 32) | lo) / 10ULL);
}

static inline void *wait_slot_va(int slot) {
	return (void *)(WAIT_BASE_VA + (u_long)slot * BY2PG);
}

void *net_waiter_page(int wait_slot) {
	if (wait_slot < 0 || wait_slot >= MAX_WAITERS || !waiters[wait_slot].used) {
		return NULL;
	}
	return wait_slot_va(wait_slot);
}

int net_stash_waiter(u_int caller_envid, void **out_page) {
	for (int i = 0; i < MAX_WAITERS; i++) {
		if (!waiters[i].used) {
			void *dst = wait_slot_va(i);
			int r = syscall_mem_map(0, (void *)REQVA, 0, dst,
						PTE_D | PTE_V | PTE_U | PTE_R | PTE_W);
			if (r < 0) {
				return r;
			}
			waiters[i].used  = 1;
			waiters[i].envid = caller_envid;
			if (out_page) {
				*out_page = dst;
			}
			return i;
		}
	}
	return -E_NO_MEM;
}

static void safe_ipc_reply(u_int whom, int retval) {
	int r;
	while ((r = syscall_ipc_try_send(whom, (u_int)retval, 0, 0)) == -E_IPC_NOT_RECV) {
		if (envs[ENVX(whom)].env_status == ENV_FREE || envs[ENVX(whom)].env_id != whom) {
			break;
		}
		syscall_yield();
	}
}

void net_wake_waiter(int wait_slot, int retval) {
	if (wait_slot < 0 || wait_slot >= MAX_WAITERS || !waiters[wait_slot].used) {
		return;
	}
	u_int whom = waiters[wait_slot].envid;
	waiters[wait_slot].used  = 0;
	waiters[wait_slot].envid = 0;
	syscall_mem_unmap(0, wait_slot_va(wait_slot));
	safe_ipc_reply(whom, retval);
}

static void handle_client_req(u_int whom, u_int req) {
	switch (req) {
	case NETREQ_IFCONFIG: {
		struct NetIfInfo *info = (struct NetIfInfo *)REQVA;
		memset(info, 0, sizeof(*info));
		memcpy(info->mac, net_cfg.mac, ETH_ALEN);
		info->link_up      = net_cfg.link_up;
		info->ip           = net_cfg.ip;
		info->netmask      = net_cfg.netmask;
		info->gateway      = net_cfg.gateway;
		info->dns          = net_cfg.dns;
		info->rx_pkts      = net_cfg.rx_pkts;
		info->tx_pkts      = net_cfg.tx_pkts;
		info->rx_bytes     = net_cfg.rx_bytes;
		info->tx_bytes     = net_cfg.tx_bytes;
		info->pktbuf_free  = pkt_free_count();
		info->pktbuf_total = PKT_POOL_SIZE;
		info->irq          = net_cfg.irq;
		safe_ipc_reply(whom, 0);
		break;
	}
	case NETREQ_PING:
		icmp_serve_ping(whom, (struct Netreq_ping *)REQVA);
		break;

	case NETREQ_SOCKET: {
		struct Netreq_socket *rq = (struct Netreq_socket *)REQVA;
		int r = -E_INVAL;
		if (rq->domain == AF_INET) {
			if (rq->type == SOCK_DGRAM) {
				r = udp_sock_open();
			} else if (rq->type == SOCK_STREAM) {
				r = tcp_sock_open();
			}
		}
		safe_ipc_reply(whom, r);
		break;
	}
	case NETREQ_BIND: {
		struct Netreq_addr *rq = (struct Netreq_addr *)REQVA;
		int r = -E_INVAL;
		if (SOCKID_IS_UDP(rq->sockid)) {
			r = udp_sock_bind(SOCKID_IDX(rq->sockid), rq->ip, rq->port);
		} else if (SOCKID_IS_TCP(rq->sockid)) {
			r = tcp_sock_bind(SOCKID_IDX(rq->sockid), rq->ip, rq->port);
		}
		safe_ipc_reply(whom, r);
		break;
	}
	case NETREQ_LISTEN: {
		struct Netreq_addr *rq = (struct Netreq_addr *)REQVA;
		int r = SOCKID_IS_TCP(rq->sockid)
			    ? tcp_sock_listen(SOCKID_IDX(rq->sockid), rq->backlog)
			    : -E_INVAL;
		safe_ipc_reply(whom, r);
		break;
	}
	case NETREQ_ACCEPT: {
		struct Netreq_addr *rq = (struct Netreq_addr *)REQVA;
		if (SOCKID_IS_TCP(rq->sockid)) {
			tcp_sock_accept(SOCKID_IDX(rq->sockid), whom, rq);
		} else {
			safe_ipc_reply(whom, -E_INVAL);
		}
		break;
	}
	case NETREQ_CONNECT: {
		struct Netreq_addr *rq = (struct Netreq_addr *)REQVA;
		if (SOCKID_IS_UDP(rq->sockid)) {
			int r = udp_sock_connect(SOCKID_IDX(rq->sockid), rq->ip, rq->port);
			safe_ipc_reply(whom, r);
		} else if (SOCKID_IS_TCP(rq->sockid)) {
			tcp_sock_connect(SOCKID_IDX(rq->sockid), whom, rq->ip, rq->port);
		} else {
			safe_ipc_reply(whom, -E_INVAL);
		}
		break;
	}
	case NETREQ_SEND: {
		struct Netreq_io *rq = (struct Netreq_io *)REQVA;
		if (SOCKID_IS_UDP(rq->sockid)) {
			int r = udp_sock_send(SOCKID_IDX(rq->sockid), rq->buf, rq->len,
					      rq->peer_ip, rq->peer_port);
			safe_ipc_reply(whom, r);
		} else if (SOCKID_IS_TCP(rq->sockid)) {
			tcp_sock_send(SOCKID_IDX(rq->sockid), whom, rq);
		} else {
			safe_ipc_reply(whom, -E_INVAL);
		}
		break;
	}
	case NETREQ_RECV: {
		struct Netreq_io *rq = (struct Netreq_io *)REQVA;
		if (SOCKID_IS_UDP(rq->sockid)) {
			udp_sock_recv(SOCKID_IDX(rq->sockid), whom, rq);
		} else if (SOCKID_IS_TCP(rq->sockid)) {
			tcp_sock_recv(SOCKID_IDX(rq->sockid), whom, rq);
		} else {
			safe_ipc_reply(whom, -E_INVAL);
		}
		break;
	}
	case NETREQ_CLOSE: {
		struct Netreq_close *rq = (struct Netreq_close *)REQVA;
		int r = -E_INVAL;
		if (SOCKID_IS_UDP(rq->sockid)) {
			r = udp_sock_close(SOCKID_IDX(rq->sockid));
		} else if (SOCKID_IS_TCP(rq->sockid)) {
			r = tcp_sock_close(SOCKID_IDX(rq->sockid));
		}
		safe_ipc_reply(whom, r);
		break;
	}
	default:
		safe_ipc_reply(whom, -E_INVAL);
		break;
	}
}

int main(void) {
	memset(&net_cfg, 0, sizeof(net_cfg));
	net_cfg.ip      = MKIP(10, 0, 2, 15);
	net_cfg.netmask = MKIP(255, 255, 255, 0);
	net_cfg.gateway = MKIP(10, 0, 2, 2);
	net_cfg.dns     = MKIP(10, 0, 2, 3);

	pkt_init();
	arp_init();
	icmp_init();
	udp_init();
	tcp_init();
	virtio_net_init();

	debugf("[net] stack ready: IP 10.0.2.15/24, GW 10.0.2.2, DNS 10.0.2.3\n");

	for (;;) {
		int r = syscall_ipc_recv_timeout((void *)REQVA, 1);

		if (r == 0) {
			u_int whom = env->env_ipc_from;
			u_int req  = env->env_ipc_value;
			u_int perm = env->env_ipc_perm;
			if (perm & PTE_V) {
				handle_client_req(whom, req);
				syscall_mem_unmap(0, (void *)REQVA);
			}
			virtio_net_poll_rx();
			ip_drain_loopback();
		} else if (r == -E_INTR) {
			virtio_net_poll_rx();
			ip_drain_loopback();
		} else if (r == -E_TIMEOUT) {
			net_cfg.ticks++;
			virtio_net_poll_rx();
			ip_drain_loopback();
			arp_tick();
			icmp_tick();
			tcp_tick();
			ip_drain_loopback();
		}
	}
	return 0;
}
