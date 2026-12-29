#include <lib.h>

int main(void) {
	struct NetIfInfo info;
	int r = netipc_ifconfig(&info);
	if (r < 0) {
		printf("ifconfig: net_serv unavailable (%d)\n", r);
		return 1;
	}

	char ip_s[20], mask_s[20], gw_s[20], dns_s[20];
	format_ip_host(info.ip, ip_s);
	format_ip_host(info.netmask, mask_s);
	format_ip_host(info.gateway, gw_s);
	format_ip_host(info.dns, dns_s);

	printf("eth0: flags=%s  mtu 1500  irq %u\n",
	       info.link_up ? "<UP,BROADCAST,RUNNING>" : "<DOWN>", info.irq);
	printf("      ether %02x:%02x:%02x:%02x:%02x:%02x  (virtio-net-mmio v2)\n",
	       info.mac[0], info.mac[1], info.mac[2],
	       info.mac[3], info.mac[4], info.mac[5]);
	printf("      inet %s  netmask %s  gateway %s  dns %s\n",
	       ip_s, mask_s, gw_s, dns_s);
	printf("      RX packets %u  bytes %u\n", info.rx_pkts, info.rx_bytes);
	printf("      TX packets %u  bytes %u\n", info.tx_pkts, info.tx_bytes);
	printf("      PktBuf pool: %u / %u free\n", info.pktbuf_free, info.pktbuf_total);
	return 0;
}
