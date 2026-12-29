# M5：微内核最小网络栈（VirtIO-Net + TCP/IP + Socket）开发设计

## 1. 目标

在保持 GMOS 微内核架构纯粹性的前提下，基于 QEMU `virt` 平台的 `virtio-net`（MMIO v2 + SLIRP 用户态网络，宿主机免 root / 免网桥配置），用纯 C 从零实现一套**结构清晰、可读性强的最小 TCP/IP 网络协议栈服务（`net_serv`）与 BSD Socket 接口**：

- 打通 **VirtIO-Net DMA → Ethernet II → ARP → IPv4 → ICMP / UDP / TCP → Socket (`fd`)** 完整收发链路；
- 将 Socket 作为第四种设备类型（`devsock`）接入 `user/lib/fd.c`，使网络连接天然支持标准 `read` / `write` / `close` / `dup` 以及 `socket` / `bind` / `listen` / `accept` / `connect` / `sendto` / `recvfrom`；
- 实现 `ifconfig`、`ping`、`dns`、`httpget`、`httpd` 等实用网络工具，支持 GMOS 访问宿主机/外网，也支持宿主机通过 `curl` 直接访问 GMOS 内部运行的 HTTP 服务。

---

## 2. 总体架构与 QEMU 网络拓扑

### 2.1 微内核网络栈分层视图

与 `fs_serv` 一致，驱动与协议栈全部运行在独立的用户态服务进程 `net_serv` 中，内核仅提供约 50 行的外部中断唤醒与带超时 IPC 原语：

```text
  [ 用户态应用: ping / dns / httpget / httpd / nc ]
                         │
        read/write/close │ socket/connect/bind/listen/accept
                         ▼
  [ 用户库: user/lib/sock.c (devsock 接入 fd.c) ]
                         │
              MOS IPC + 共享数据页 (NETREQ_*)
                         ▼
  ┌──────────────────────────────────────────────────────┐
  │            微内核网络服务进程 net_serv (net/)         │
  │  ┌────────────────────────────────────────────────┐  │
  │  │ Socket 层: UDP PCB / TCP TCB (状态机+环形缓冲) │  │
  │  ├───────────┬────────────────┬───────────────────┤  │
  │  │ ICMP (1)  │    UDP (17)    │     TCP (6)       │  │
  │  ├───────────┴────────────────┴───────────────────┤  │
  │  │        IPv4 (校验和 / 路由选择)       │  ARP 表 │  │
  │  ├──────────────────────────────────────┴─────────┤  │
  │  │        Ethernet II 帧封装与分用 + PktBuf 池     │  │
  │  ├────────────────────────────────────────────────┤  │
  │  │    VirtIO-Net v2 驱动 (RX 预投递环 / TX 发送环) │  │
  │  └────────────────────────────────────────────────┘  │
  └──────────▲───────────────────────────────│───────────┘
             │ PLIC SEIP / 10ms 超时唤醒      │ sys_read_dev / sys_write_dev
             │                               ▼ (0xA0001000 ~ 0xA0008000)
  ┌──────────┴───────────────────────────────┴───────────┐
  │  GMOS 内核: PLIC 中断转发 + sys_ipc_recv_timeout      │
  └──────────────────────────│───────────────────────────┘
                             ▼
     QEMU virt virtio-net-device + SLIRP (-netdev user)
     本机: 10.0.2.15/24  网关/宿主机: 10.0.2.2  DNS: 10.0.2.3
```

### 2.2 QEMU 启动参数（免特权 SLIRP 模式）

`Makefile` 中 `qemu_common_flags` 追加：

```text
-netdev user,id=net0,hostfwd=tcp::18080-:80,hostfwd=udp::19999-:9999 \
-device virtio-net-device,netdev=net0
```

- 无需宿主机 `sudo` 或配置 `tap/br0`；
- GMOS 静态/默认配置为 IP `10.0.2.15`、子网掩码 `255.255.255.0`、默认网关 `10.0.2.2`、DNS `10.0.2.3`；
- 宿主机访问 `127.0.0.1:18080` 即可直连 GMOS 内的 `80` 端口。

### 2.3 内核侧最小事件机制（解决收包、IPC 与定时器的三路复用）

与磁盘“有请求才读写”不同，网络数据包随时可能异步到达，且 TCP 重传需要周期定时。为避免 `net_serv` 死等 `ipc_recv` 漏收网卡包、也避免无包时 `while(1)` 空转烧满 CPU，内核补充两项极简机制：

1. **PLIC 外部中断与 IRQ 唤醒绑定（`kern/plic.c`、`kern/traps.c`）**：
   - 初始化 QEMU `virt` PLIC（物理基址 `0x0C000000`，补充内核页表 MMIO 映射），使能 `sie.SEIE`（bit 9）；
   - 新增系统调用 `sys_irq_register(u_int irq)`：`net_serv` 启动时注册其探测到的 `virtio-net` PLIC 中断号（槽位 `0x10001000 + k * 0x1000` 对应 `IRQ = 1 + k`）；
   - 当网卡收包触发 S 态外部中断（`scause = 0x80000009`）时，内核从 PLIC `claim` 读取 IRQ、标记该 IRQ 已触发并 `complete`，若绑定的 `net_serv` 正在等待事件则立即唤醒它。
2. **带超时与中断唤醒的 `sys_ipc_recv_timeout(u_int dstva, u_int timeout_ticks)`**：
   - `net_serv` 主循环调用 `ipc_recv_event(&caller, REQVA, 1)` 进入休眠，由以下三类事件之一唤醒：
     - **返回 `0`**：收到普通用户进程发来的 `NETREQ_*` Socket 请求；
     - **返回 `-E_INTR`**：收到 `virtio-net` PLIC 中断通知，立即批量排空 `RX Ring`；
     - **返回 `-E_TIMEOUT`**：经过 1 个时钟滴答（如 ~10ms），推进 TCP 重传计时器与 ARP 缓存老化。

---

## 3. 协议栈核心模块设计

### 3.1 零拷贝报文缓冲池（`net/pktbuf.h`、`net/pktbuf.c`）

协议栈分层封装/解封装时绝不能每层 `memcpy`。采用对标 Linux `sk_buff` 的精简游标缓冲结构：

```c
#define PKT_BUF_SIZE 2048
#define PKT_HEADROOM 128   // 预留给 VirtIO(12) + Eth(14) + IP(20) + TCP(20)

struct PktBuf {
    u_char storage[PKT_BUF_SIZE];
    u_char *data;          // 当前层起始指针
    u_int len;             // 当前层有效字节数
    struct PktBuf *next;   // 用于挂入 ARP 等待队列或 Socket 接收队列
};
```

- **分配（`pkt_alloc`）**：从定长空闲池（如 128 个 `PktBuf`）取出，初始化 `data = storage + PKT_HEADROOM, len = 0`；
- **向下加头（`pkt_push(pkt, hdr_len)`）**：`data -= hdr_len; len += hdr_len;` 直接返回头部指针填字段；
- **向上剥头（`pkt_pull(pkt, hdr_len)`）**：`data += hdr_len; len -= hdr_len;` 零拷贝交给上一层。

### 3.2 VirtIO-Net v2 驱动（`net/virtio_net.c`）

- **设备探测**：遍历 `0xA0001000 ~ 0xA0008000`（步长 `0x1000`），匹配 `MAGIC == 0x74726976`、`VERSION == 2`、`DEVICE_ID == 1`（网络设备），从 `VIRTIO_MMIO_CONFIG` 读取 6 字节本机 MAC 地址，协商基础特性位 `VIRTIO_NET_F_MAC`（关闭 `CSUM` / `GSO` / `MRG_RXBUF` 等复杂卸载，保持 12 字节定长 `virtio_net_hdr`）。
- **双 Virtqueue 环形队列**：
  - `Queue 0 (RX)`：初始化时预先分配 16 个页内对齐 DMA 缓冲区（每槽 `12B hdr + 1514B frame`），设置 `VRING_DESC_F_WRITE` 全部投递给 `avail` 环并通知设备；每次收包从 `used` 环取出拷入 `PktBuf`，随即将该 DMA 槽重新投回 `avail` 环补充水位；
  - `Queue 1 (TX)`：发送时前置清零的 12 字节 `virtio_net_hdr`，通过 `get_pa()` 填入物理地址投递到 `TX avail` 环并写 `QUEUE_NOTIFY = 1`，在下一次发包或中断时回收 `TX used` 环中的已完成槽位。

### 3.3 以太网层与非阻塞 ARP（`net/eth.c`、`net/arp.c`）

- **Ethernet II（14 字节首部）**：收包校验目标 MAC（本机 MAC 或广播 `ff:ff:ff:ff:ff:ff`），按大端 `ethertype` 分发给 `arp_input`（`0x0806`）或 `ip_input`（`0x0800`）。
- **ARP 缓存与待发包挂起队列（16 槽位）**：
  - 状态机：`ARP_FREE` / `ARP_PENDING` / `ARP_RESOLVED`（带过期时间戳）；
  - **收包路径**：若为 ARP Request 且目标 IP 等于 `10.0.2.15`，原地构造并发送单播 ARP Reply；若更新或命中已有/待决表项，写入发送方 MAC 置为 `ARP_RESOLVED`，**并立即将挂在该表项 `pending_pkt` 上的待发 IP 包封装发出**；
  - **发包路径（绝不阻塞主循环）**：`arp_resolve(next_hop_ip, pkt)` 命中 `ARP_RESOLVED` 直接返回 MAC 发帧；未命中则新建 `ARP_PENDING` 表项、将 `pkt` 挂到 `pending_pkt`、广播发送一次 ARP Request 后**立即返回**，主循环继续正常收包。

### 3.4 IPv4 与 ICMP（`net/ip.c`、`net/icmp.c`）

- **IPv4**：
  - 实现标准 RFC 1071 16 位反码求和 `inet_cksum()`，以及主机/网络字节序转换宏（`htons`/`ntohs`/`htonl`/`ntohl`）；
  - 收包检查：`version == 4`、`ihl >= 5`、首部校验和正确、目标 IP 为本机或广播、不支持分片重组（超 MTU 分片包直接丢弃，聚焦最小教学集），剥去 `ihl * 4` 字节后按 `proto` 分发；
  - 发包路由：若 `(dst_ip & netmask) == (local_ip & netmask)` 则下一跳为 `dst_ip`，否则下一跳交给默认网关 `10.0.2.2`。
- **ICMP**：
  - 收到 `ICMP_ECHO_REQUEST (type=8)`：交换源目 IP，改为 `ICMP_ECHO_REPLY (type=0)` 重新计算校验和并发回（使外部主机能直接 `ping` 通 GMOS）；
  - 收到 `ICMP_ECHO_REPLY (type=0)`：匹配 `id` 与 `seq`，唤醒正在等待 `ping` 结果的用户进程并传递载荷与时间戳。

### 3.5 UDP 与最小可用 TCP（`net/udp.c`、`net/tcp.c`）

- **UDP**：
  - 维护 `NUDP = 16` 个 UDP 控制块（绑定本地端口、可选远端地址、定长接收包链表 `rx_queue` 上限 16 包）；
  - 自动分配临时端口（`49152 ~ 65535`），计算 IPv4 伪首部 + UDP 校验和；收到数据报按 `dst_port` 入队，若有关联的挂起 `recvfrom` 客户端则立即通过 IPC 唤醒并拷出数据。
- **最小 TCP（可靠字节流）**：
  - 维护 `NTCP = 16` 个 TCP 控制块（TCB）：
    - 四元组：`(local_ip, local_port, remote_ip, remote_port)`；
    - 完整状态机：`CLOSED`、`LISTEN`、`SYN_SENT`、`SYN_RCVD`、`ESTABLISHED`、`FIN_WAIT_1`、`FIN_WAIT_2`、`CLOSE_WAIT`、`LAST_ACK`、`TIME_WAIT`；
    - 序号窗口：`snd_una`、`snd_nxt`、`snd_wnd`、`rcv_nxt`；
    - 缓冲区：8 KiB 环形接收缓冲 `rx_ring` + 4 KiB 发送/未确认重传缓冲 `tx_buf`（采用**单段/小窗口停等或顺次确认**策略：每次最多在途 1~2 个 MSS=1460B 数据段，收到 `ACK` 推进 `snd_una`，大幅简化乱序重组复杂度，同时 100% 兼容标准 Linux/QEMU TCP 对端）；
  - **超时重传（RTO）**：由 `net_serv` 的 10ms 定时事件扫描有未确认段（`SYN` / `DATA` / `FIN`）的 TCB，初始 RTO 200ms，指数退避最多重传 5 次，超时失败则发 `RST` 并唤醒客户端返回 `-E_TIMEDOUT`。

### 3.6 Socket IPC 协议与 `devsock` 文件描述符层（`net/serv.c`、`user/lib/sock.c`）

- **延迟回复（Deferred IPC Reply）解决多客户端并发阻塞**：
  - 普通请求（如 `NETREQ_SOCKET`、`NETREQ_BIND`、`NETREQ_LISTEN`、`NETREQ_CLOSE`）：`net_serv` 同步处理完立即 `ipc_send(caller, ret, 0, 0)` 返回；
  - 可能阻塞的请求（`NETREQ_CONNECT` 等三次握手、`NETREQ_ACCEPT` 等新连接、`NETREQ_RECV` 等数据到达）：若当前未就绪，`net_serv` 将 `{caller_envid, req_page_va}` 保存在对应 TCB/PCB 的 `waiter` 槽位中，**不立即调用 `ipc_send` 回复**（客户端进程自然挂起在接收返回值的 `ipc_recv` 中），`net_serv` 立刻回到主循环继续服务其他客户端和网卡中断；待握手完成或数据到达时，`net_serv` 将数据写入共享页并调用 `ipc_send(waiter_envid, bytes, ...)` 精准唤醒该客户端。
- **`devsock` 融入统一 `fd`**：
  - 在 `user/include/fd.h` 新增 `struct Sockfd { struct Fd s_fd; int s_sockid; int s_type; };`，在 `user/lib/fd.c` 的 `devtab[]` 注册 `devsock`；
  - `read(fd, buf, n)` 自动映射为 `recv(fd, buf, n)`，`write(fd, buf, n)` 自动映射为 `send(fd, buf, n)`，`close(fd)` 自动触发 TCP `FIN` 挥手与资源释放；
  - 用户程序甚至可以通过 `dup(sock_fd, 0); dup(sock_fd, 1);` 把任意命令行程序的标准输入输出直接挂到 TCP 网络连接上！

---

## 4. 用户态网络工具集（`user/`）

| 命令 | 示例用法 | 功能说明 |
| :--- | :--- | :--- |
| `ifconfig` | `ifconfig` | 显示 VirtIO-Net MAC、本机 IP/掩码/网关及 RX/TX 包计数 |
| `ping` | `ping 10.0.2.2` | 发送 4 次 ICMP Echo Request，利用 `rdtime` 计算并打印 RTT |
| `dns` | `dns example.com` | 通过 UDP Socket 向 `10.0.2.3:53` 发送 DNS 查询并打印解析出的 IPv4 |
| `httpget` | `httpget 10.0.2.2 8000 /hello.c` | 建立 TCP 连接发送 HTTP GET，将响应体输出到标准输出（可重定向保存） |
| `httpd` | `httpd &` | 后台监听 TCP `80` 端口，将文件系统中的静态文件作为 HTTP 响应返回 |

---

## 5. 涉及文件

- 内核修改（极简事件与 PLIC 支撑）：`Makefile`、`include/mmu.h`、`include/syscall.h`、`kern/pmap.c`、`kern/plic.c`（新增）、`kern/traps.c`、`kern/syscall_all.c`、`init/init.c`（启动 `net_serv`）
- 新增微内核网络服务（`net/`）：
  - `net/Makefile`、`net/net.h`、`net/pktbuf.h`、`net/pktbuf.c`
  - `net/virtio_net.c`、`net/eth.c`、`net/arp.c`、`net/ip.c`、`net/icmp.c`、`net/udp.c`、`net/tcp.c`、`net/serv.c`
- 用户库 Socket 接口：`user/include/fd.h`、`user/include/socket.h`（新增）、`user/include/netreq.h`（新增）、`user/lib/fd.c`、`user/lib/sock.c`（新增）
- 用户态工具与测试：`user/ifconfig.c`、`user/ping.c`、`user/dns.c`、`user/httpget.c`、`user/httpd.c`、`user/testnet.c`

---

## 6. 验收标准

1. 启动 QEMU 后 `net_serv` 成功探测 `virtio-net`、读取 MAC 地址并注册 PLIC 中断；
2. **ARP + ICMP 验证**：GMOS Shell 内执行 `ping 10.0.2.2` 4 包 0% 丢包并打印合理 RTT；
3. **UDP 验证**：执行 `dns`（或宿主机向 `127.0.0.1:19999` 收发 UDP 包）双向收发无误，校验和正确；
4. **TCP 客户端 + 服务端双向验证**：
   - 宿主机启动 `python3 -m http.server 8000`，GMOS 内执行 `httpget 10.0.2.2 8000 /hello.c > /hello.c` 完整拉取文件（配合 M4 甚至可直接 `cc /hello.c -o /hello && /hello`！）；
   - GMOS 内启动 `httpd &`，宿主机执行 `curl -s http://127.0.0.1:18080/motd` 返回与 GMOS `/motd` 完全一致的内容，多次并发请求无连接泄漏、无死锁、退出后 `PktBuf` 零泄漏。
