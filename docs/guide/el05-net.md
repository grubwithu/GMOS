# Extra Lab 05：微内核最小网络栈（VirtIO-Net + TCP/IP + Socket）

> **挖空起始分支**：`el-05`（完成 EL04 提交后执行 `git merge el-05` 合入本关脚手架，用 `grep -rn "Exercise EL5" kern net user` 查看全部 12 处填空）
> **标准答案分支**：`feat/el-05`（卡壳或验收后可执行 `git diff el-05..feat/el-05 -- kern net user` 对照本关填空标准答案）

---

## EL05.1 实验目的

1. 坚守微内核（Microkernel）设计哲学，在**不把任何网卡驱动或 TCP/IP 代码塞进内核**的前提下，通过 ~100 行内核 PLIC 中断转发与超时 IPC 原语，在独立的用户态服务进程 `net_serv`（`envs[2]`）中从零建成完整网络协议栈；
2. 深入理解 RISC-V 平台级中断控制器 **PLIC** 的 S-mode 上下文映射，以及微内核用户态驱动处理**电平触发（Level-Triggered）外设中断**的“先屏蔽 Complete、用户态 ACK 后再解屏蔽”防中断风暴范式；
3. 掌握 **VirtIO-Net MMIO v2（Modern VirtIO 1.0）** 双 Virtqueue（RX 预投递接收环 + TX 发送环）DMA 编程，以及对标 Linux `sk_buff` 的零拷贝游标缓冲池 `PktBuf`；
4. 亲手打通 **Ethernet II → 非阻塞 ARP（带待发包挂起队列）→ IPv4（含本地环回）→ ICMP → UDP → 可靠字节流 TCP（完整状态机 + RTO 指数退避重传）** 全链路；
5. 利用**延迟 IPC 回复（Deferred IPC Reply）** 机制实现多客户端非阻塞并发服务，将 BSD Socket 作为第四类标准文件描述符设备（`devsock`）无缝融入 `read / write / close / dup`，最终实现**通过 HTTP 从网络拉取 C 源码保存到 ext4、再用自研 `cc` 编译运行**的五实验大满贯闭环！

---

## EL05.2 微内核网络架构与 QEMU SLIRP 拓扑

我们在 `Makefile` 的 `qemu_common_flags` 末尾追加 QEMU 用户态 SLIRP 网络设备（注意放在 `virtio-blk-device` 之后，使磁盘固定保持在 `0xA0008000` 槽位，网卡自动分配到 `0xA0007000` 槽位，无需宿主机 `sudo` 或网桥配置）：

```makefile
qemu_net_flags := -netdev user,id=net0,hostfwd=tcp::18080-:80,hostfwd=udp::19999-:9999 \
                  -device virtio-net-device,netdev=net0
```

在 QEMU SLIRP 虚拟局域网中：
- **GMOS 本机 IP**：`10.0.2.15/24`
- **虚拟网关 / 宿主机**：`10.0.2.2`（直接响应 ARP 与 ICMP `ping`）
- **虚拟 DNS 服务器**：`10.0.2.3`（UDP `53` 端口）
- **宿主机端口转发**：宿主机访问 `http://127.0.0.1:18080/motd` 会直通 GMOS 内监听 `80` 端口的 `httpd`！

```text
 [ ping / dns / httpget / httpd / testnet ]
                     │  socket/connect/accept + read/write/close
                     ▼
 [ 用户库: user/lib/sock.c (devsock 接入 fd.c) ]
                     │  MOS IPC + 共享请求页 (NETREQ_*)
                     ▼
 ┌───────────────────────────────────────────────────┐
 │      微内核网络服务进程 net_serv (envs[2])        │
 │  Socket 层 (UDP PCB / TCP TCB + 延迟 IPC 等待槽)  │
 │  ICMP (Echo/Ping) │   UDP (17)   │    TCP (6)     │
 │         IPv4 (RFC1071 校验和 / 路由 / 环回)       │
 │         Ethernet II 帧分用  +  非阻塞 ARP 缓存    │
 │         VirtIO-Net v2 (RX 16槽预投递 / TX 16槽)   │
 │         零拷贝 PktBuf 游标缓冲池 (128 x 2048B)    │
 └────────▲──────────────────────────────│───────────┘
          │ -E_INTR / -E_TIMEOUT / 0     │ sys_read_dev / sys_write_dev
 ┌────────┴──────────────────────────────▼───────────┐
 │ GMOS 内核: PLIC 中断转发 + sys_ipc_recv_timeout   │
 └───────────────────────────────────────────────────┘
```

---

## EL05.3 内核侧最小事件机制与三个硬件真坑

与“只有客户端发请求才去读写扇区”的磁盘服务 `fs_serv` 不同，网络协议栈面临**三路异步事件源**：① 客户端发来的 Socket IPC 请求；② 外部随时到达的数据包触发网卡中断；③ TCP 超时重传与 ARP 老化需要的 10ms 周期定时器。

为此我们在内核补充 PLIC 驱动（`kern/plic.c`）与两个系统调用：`SYS_irq_register(u_int irq)` 和 `SYS_ipc_recv_timeout(void *dstva, u_int timeout_ticks)`（将 `CLOCK_TIME_INCREASE` 调整为 `100000`，即 10 MHz 时钟下的 10ms 滴答）。在动手实现时，请特别留意以下**三个 RISC-V 硬件与微内核真坑**：

### 真坑 1：PLIC 的 Sv32 大页映射与 Hart 0 S-mode Context 编号
- QEMU `virt` 的 PLIC 位于物理地址 `0x0C000000`（跨度逾 2 MiB，小于 `UTOP`！）。绝不能直接等值映射在低地址用户区，而应在 `riscv_mmu_enable()` 中用**一条 4 MiB Sv32 Superpage（一级页表叶子项）** 将物理 `0x0C000000` 映射到内核高地址 `VIR_PLIC_BEGIN = 0xAC000000`：
  ```c
  cur_pgdir[PDX(VIR_PLIC_BEGIN)] =
      ((PHY_PLIC_BEGIN >> 12) << 10) | PTE_V | PTE_R | PTE_W | PTE_A | PTE_D | PTE_G;
  ```
  **别忘了**在 `kern/env.c` 的 `env_setup_vm()` 中把这一项同步拷贝到每个用户进程的 `e->env_pgdir[PDX(VIR_PLIC_BEGIN)]`，否则当前运行用户页表时触发外部中断进入内核访问 PLIC 会立刻缺页！
- 在 QEMU `virt` 中，每个 Hart 有 M 态和 S 态两个 PLIC Context：Hart 0 的 M-mode 是 Context `0`，**Hart 0 的 S-mode 是 Context `1`**！因此 Enable 寄存器位于 `+0x2080`，Threshold 位于 `+0x201000`，Claim/Complete 位于 `+0x201004`；只需在 Hart 0 的 `clock_init()` 中开启 `sie` 的 `INT_EXT`（bit 9）。

### 真坑 2：VirtIO-MMIO 电平触发中断风暴防护（微内核核心技巧！）
VirtIO-MMIO 的中断线是**高电平触发**的——只要用户态驱动还没向网卡的 `VIRTIO_MMIO_INTERRUPT_ACK (0x064)` 写确认，硬件中断线就一直拉高！如果内核在 `plic_handle_irq()` 里刚读完 `claim` 就立刻写 `complete` 并返回用户态，**PLIC 会在 `sret` 的同一纳秒再次触发外部中断，形成死循环中断风暴，`net_serv` 连一条用户态指令都跑不到！**

标准微内核解法非常优雅：
1. 内核 `plic_handle_irq()` 读出 `irq = PLIC_CLAIM_S0` 后，**先在 `PLIC_ENABLE_S0` 中清除 `(1U << irq)` 屏蔽该中断源**，然后再写 `PLIC_CLAIM_S0 = irq` 完成本次 Claim；
2. 若绑定的 `net_serv` 正阻塞在 `env_ipc_recving`，立即将其唤醒并置返回值 `e->env_tf.regs[10] = -E_INTR`（若 `net_serv` 此刻正在忙，则置 `irq_pending[irq] = 1`）；
3. `net_serv` 回到用户态写完 `VIRTIO_MMIO_INTERRUPT_ACK`、排空 RX 队列后，下一轮调用 `sys_ipc_recv_timeout()` 时，内核自动重新打开 `PLIC_ENABLE_S0 |= (1U << e->env_irq)`（若 `irq_pending` 为 1 则直接返回 `-E_INTR` 不睡眠）！

### 真坑 3：S-mode 空闲态收到外部中断与 U-mode `rdtime` 计数器权限
1. 当 Hart 0 正在 `cpu_idle_enter`（**S-mode**，`curenv == NULL`）中执行 `wfi` 时收到 PLIC 中断（`scause = 0x80000009`）：如果 `plic_handle_irq()` 执行完直接 `break` 走 `RESTORE_SOME`，由于 `RESTORE_SOME` 会无条件清除 `SSTATUS_SPP` 返回 **U-mode**，CPU 会以 U-mode 权限跳回内核的 `cpu_idle_enter` 指令地址，瞬间触发 `Instruction Page Fault (0xc)`！正确做法是在 `case 0x9:` 末尾加上 **`if (curenv == NULL) schedule(0);`**——不仅避免了向 S-mode 错用 `RESTORE_SOME`，还能让空闲的 Hart 0 零延迟立刻切入刚刚被唤醒的 `net_serv`！
2. 为了在用户态精准测量微秒级 `ping` RTT，需要在 `trap_begin()` 中执行 **`csrw scounteren, 0x7`**，授权 U-mode 读取 `rdtime / rdtimeh`（10 MHz 时钟除以 10 即为精确微秒数）。

> **Exercise EL5.1** 实现 PLIC 防中断风暴处理与 `sys_ipc_recv_timeout`（`kern/plic.c` & `kern/syscall_all.c`，共 2 空）
> 1. **`(1/2)` `plic_handle_irq`（`kern/plic.c`）**：针对电平触发的 VirtIO-MMIO 中断，**先**清除 `PLIC_ENABLE_S0` 中的 `(1U << irq)` 屏蔽该中断源，**再**写 `PLIC_CLAIM_S0 = irq` 完成 Claim；随后在 `sched_lock` 下检查绑定的 `irq_owner[irq]`，若正阻塞在 `env_ipc_recving` 则置返回值 `regs[10] = -E_INTR` 立即唤醒插入队首，否则置 `irq_pending[irq] = 1`；
> 2. **`(2/2)` `sys_ipc_recv_timeout`（`kern/syscall_all.c`）**：若当前进程绑定了 `env_irq`，先调用 `plic_unmask_for_env` 重开中断并检查 `plic_consume_pending`（有挂起则直接返回 `-E_INTR`）；保存 `e->env_tf` 后在 `sched_lock` 下再次检查挂起中断，若无则设置 `env_ipc_dstva`、`env_ipc_recving = 1`、`env_ipc_timeout = timeout_ticks`、切回 `kpgdir` 并调用 `schedule(1)`。

---

## EL05.4 零拷贝 `PktBuf` 与 VirtIO-Net v2 驱动

### 1. 游标式报文缓冲池（`net/pktbuf.c`）

网络包在下发时要依次套上 TCP/UDP(20/8B) → IPv4(20B) → Ethernet(14B) 首部，上收时要依次剥去首部。预留 `PKT_HEADROOM = 128` 字节前置空间的 `PktBuf`（池容量 128 个）让加头 `pkt_push` 与剥头 `pkt_pull` 都只是 $O(1)$ 的指针加减，全程零拷贝！同时提供 `pkt_free_count()` 供 `ifconfig` 与 `testnet` 实时监控是否有任何报文内存泄漏。

### 2. VirtIO-Net v2 的 12 字节头部陷阱（`net/virtio_net.c`）

在 QEMU `-global virtio-mmio.force-legacy=false`（VirtIO-MMIO `VERSION == 2`）下有一个非常隐蔽的规范细节：
- 如果驱动只写 `DRIVER_FEATURES_SEL = 0`（协商 `VIRTIO_NET_F_MAC` bit 5），而**没有**在 `DRIVER_FEATURES_SEL = 1` 中协商 **`VIRTIO_F_VERSION_1`（bit 32，即高字 bit 0）**，QEMU 会退回 Legacy 的 **10 字节** `virtio_net_hdr`，导致以太网帧首字节偏移错位 2 字节、全网丢包！
- 只要显式在 `SEL = 0` 协商 `1U << 5`（`VIRTIO_NET_F_MAC`）、在 `SEL = 1` 协商 `1U << 0`（`VIRTIO_F_VERSION_1`），QEMU 就会严格按 VirtIO 1.0 规范使用定长 **12 字节**的 `struct virtio_net_hdr_v1`！

驱动初始化流程：
1. 扫描 `0xA0001000 .. 0xA0008000` 找到 `DEVICE_ID == 1` 的槽位，计算 `irq = 1 + (base - 0xA0001000) / 0x1000`（通常为 `0xA0007000`, `IRQ 7`）；
2. 读取 `VIRTIO_MMIO_CONFIG` 前 6 字节拿到本机 MAC（QEMU 默认为 `52:54:00:12:34:56`）；
3. 建立 `Queue 0 (RX)` 和 `Queue 1 (TX)`（各 `16` 个描述符，每槽 `2048` 字节，每页恰好放 2 槽绝不跨物理页边界）：将 16 个 RX 槽全部置 `VRING_DESC_F_WRITE` 预先投递进 `rx_avail`；
4. 调用 `syscall_irq_register(irq)` 并写 `QUEUE_NOTIFY = 0` 启动收包！

> **Exercise EL5.2** 实现零拷贝 `PktBuf` 游标原语与 VirtIO-Net RX 收包环（`net/pktbuf.c` & `net/virtio_net.c`，共 2 空）
> 1. **`(1/2)` `pkt_push` & `pkt_pull`（`net/pktbuf.c`）**：实现前置空间压头 `pkt_push`（校验 Headroom 下溢后前移 `data`、增加 `len`）与剥头 `pkt_pull`（后移 `data`、减小 `len` 并返回原首地址）；
> 2. **`(2/2)` `virtio_net_poll_rx`（`net/virtio_net.c`）**：读取并向 `VIRTIO_MMIO_INTERRUPT_ACK` 写确认拉低中断线，循环排空 `rx_used` 环：剥去 12 字节 `struct virtio_net_hdr_v1` 将以太网帧拷入新 `PktBuf` 送入 `eth_input(pkt)`，再把描述符重新挂回 `rx_avail` 并写 `VIRTIO_MMIO_QUEUE_NOTIFY = 0` 通知网卡。

---

## EL05.5 Ethernet、非阻塞 ARP、IPv4 与 ICMP

这一层有三个非常漂亮且容易出错的协议实现要点：

1. **字节对齐安全的 RFC 1071 反码校验和（`inet_cksum` / `inet_pseudo_cksum`）**：
   注意以太网首部是 **14 字节**（`14 % 4 == 2`），因此紧随其后的 IPv4 / TCP / UDP 首部在内存中全部处于 **2 字节对齐而非 4 字节对齐**的位置！所有线上协议头结构体务必加上 `__attribute__((packed))`，计算 16 位校验和时按字节拼成大端 16 位字 `((uint32_t)p[i] << 8) | p[i + 1]` 累加折叠，既无未对齐访存隐患，又免去了大小端混淆。
2. **IPv4 收包必须按 `ntohs(iph->tot_len)` 裁剪尾部填充！**
   以太网最小帧长为 60 字节（不含 FCS）。当对端发来一个短包（如 40 字节的 TCP 纯 `SYN` 或 `ACK`）时，以太网帧载荷会被补零到 46 字节。如果 `ip_input()` 不执行 **`pkt->len = tot_len;`** 把以太网尾部补零裁掉，传给 `tcp_input()` 的报文长度就会多出 6 字节，导致 TCP 伪首部校验和计算直接失败！
3. **非阻塞 ARP 挂起队列 + 本地环回（Loopback）**：
   - 当 `ip_output()` 发送目标为 `127.0.0.0/8` 或本机 IP `10.0.2.15` 时，直接挂入内存 `loopback` 队列由主循环排空回调 `ip_input()`，使本机内部 Client ↔ Server 通信零延迟互通；
   - 发送外部包时，若下一跳 IP 尚未在 ARP 表中解析，**绝不能在 `arp_output_ip()` 里死循环等待 ARP Reply**！应当创建 `ARP_PENDING` 表项，把待发 `PktBuf` 挂到该表项的 `pending_head` 链表上，发出一帧广播 ARP Request 后立即返回主循环；待 `arp_input()` 收到 ARP Reply 调用 `arp_learn()` 时，自动遍历 `pending_head` 把挂起的 IP 包全部封装发出！

> **Exercise EL5.3** 实现非阻塞 ARP 待发挂起队列与唤醒刷包（`net/arp.c`，共 2 空）
> 1. **`(1/2)` `arp_learn`**：记录对端 MAC 并置 `ARP_RESOLVED`，随后遍历排空该表项 `pending_head` 上挂起的全部待发 IP 包，逐一调用 `eth_output(p, e->mac, ETH_TYPE_IP)` 发出；
> 2. **`(2/2)` `arp_output_ip`**：若目标 IP 已 `ARP_RESOLVED` 则直接 `eth_output`；若未命中则分配 `ARP_PENDING` 表项并广播一帧 `send_arp_request(next_hop_ip)`，将当前 `pkt` 挂入 `e->pending_head / pending_tail`（满 8 包时丢弃最老包防耗尽缓冲池）后立即非阻塞返回。

> **Exercise EL5.4** 实现 IPv4 尾部裁剪分用与 ICMP Ping 延迟唤醒（`net/ip.c` & `net/icmp.c`，共 2 空）
> 1. **`(1/2)` `ip_input`（`net/ip.c`）**：执行 `pkt->len = tot_len` 裁掉以太网最小帧补零，校验 `inet_cksum(iph, ihl) == 0`、丢弃分片包并确认目标 IP 属于本机/环回/广播，调用 `pkt_pull(pkt, ihl)` 剥去 IP 头后按 `proto` 分发给 `icmp_input`、`udp_input` 或 `tcp_input`；
> 2. **`(2/2)` `icmp_input`（`net/icmp.c`）**：收到 `ICMP_ECHO_REQUEST` 时构造 `ICMP_ECHO_REPLY` 原路回包；收到 `ICMP_ECHO_REPLY` 时匹配 `ping_waiters[]` 中的 `(id, seq)`，用 `net_time_usec() - w->sent_usec` 算出微秒 RTT 填入 `net_waiter_page(w->wait_slot)`，调用 `net_wake_waiter(ws, 0)` 唤醒阻塞的 `ping` 进程！

---

## EL05.6 UDP、可靠 TCP 状态机、延迟 IPC 回复与 `devsock`

### 1. 延迟 IPC 回复（Deferred IPC Reply）：单线程服务多阻塞客户端的秘诀

假设 `httpd` 调用 `accept()` 阻塞等待连接，与此同时你在另一个终端运行 `ping 10.0.2.2` 或 `httpget`。如果 `net_serv` 在处理 `httpd` 的 `accept()` 时卡住不返回，整个系统的网络服务就死锁了！

在 `net/serv.c` 中，我们利用微内核共享页映射实现**延迟 IPC 回复**：
- 客户端在用户库 `user/lib/sock.c` 中将参数填入页对齐的 `netipcbuf[4096]`，调用 `ipc_send(net_envid, req_type, netipcbuf, PTE_D | PTE_V | PTE_U | PTE_R | PTE_W)` 后，紧接着调用 `ipc_recv(&whom, 0, 0)` 等待结果；
- 注意此时 `net_serv` 在 `REQVA (0x0FFFF000)` 收到的页面与该客户端的 `netipcbuf` **共享同一张物理页**！
- 若请求当前需要等待（如 `NETREQ_PING` 等回包、`NETREQ_ACCEPT` 等三次握手、`NETREQ_CONNECT` 等 `SYN|ACK`、`NETREQ_RECV` 等数据到达）：`net_serv` 调用 `net_stash_waiter()` 把 `REQVA` 转映射到专属等待区 `WAIT_BASE_VA + slot * 4096`，记录 `{slot, caller_envid}`，然后直接解除 `REQVA` 映射回到主循环（**此时不调 `ipc_send`，客户端自然安静休眠在内核里**）；
- 一旦目标网络事件完成（或超时），协议栈直接往 `net_waiter_page(slot)` 里写好返回数据（如收到的字节流、对端 IP/端口、RTT），调用 `net_wake_waiter(slot, retval)` 解除 `WAIT_BASE_VA` 映射并向 `caller_envid` 发送返回值精准唤醒客户端！

> **Note EL5.1**
> 在 `user/lib/sock.c` 中要注意一个极易忽视的缓冲区覆盖细节：调用方（如 `netipc_ping`）往往是**先往 `netipcbuf` 填好请求结构体，再调用 `netipc(req_type)`**。千万不要在 `netipc()` 内部首次初始化时随手写一句 `netipcbuf[0] = 0;`，否则会把请求结构体首字段（例如目标 IP `10.0.2.2` 的最低字节 `0x02`）偷偷清零成 `10.0.2.0`，导致第一包莫名超时！

### 2. UDP 控制块与最小可靠 TCP（`net/udp.c`、`net/tcp.c`）

- **UDP（`NUDP = 16`）**：支持 `bind`、自动分配临时端口（`49152..65535`）、IPv4 伪首部校验和以及每 Socket 最多 16 包的接收队列（利用 `PktBuf` 的 Headroom 存放源 IP/端口元数据，无需额外 `malloc`！）。
- **TCP（`NTCP = 16`）**：实现标准 10 状态机（`CLOSED`、`LISTEN`、`SYN_SENT`、`SYN_RCVD`、`ESTABLISHED`、`FIN_WAIT_1`、`FIN_WAIT_2`、`CLOSE_WAIT`、`LAST_ACK`、`TIME_WAIT`）：
  - `LISTEN` 收到 `SYN` 时分配子 TCB 进入 `SYN_RCVD` 并回复 `SYN|ACK`；收到第三次握手 `ACK` 进入 `ESTABLISHED` 后推入父 Socket 的 `accept_q`（若父进程正阻塞在 `accept_wait_slot` 则立即唤醒返回新连接 `sockid`！）；
  - 每个连接配备 8 KiB 环形接收缓冲 `rx_ring`；发送端采用简洁可靠的**单在途段（1 × MSS=1460B）确认推进 + 200ms 初始 RTO 指数退避重传**策略：代码不到 550 行，却能稳定跑通任意长度的跨多段大文件传输，且与 Linux / QEMU 标准 TCP 协议栈 100% 互通；
  - 收到 `FIN` 置 `peer_eof = 1` 并唤醒 `recv_wait_slot` 返回 `0`（标准 POSIX EOF）；用户调用 `close()` 时自动发起 `FIN|ACK` 挥手，进入 `TIME_WAIT / CLOSED` 后自动回收孤儿 TCB。

### 3. `devsock` 融入统一文件描述符与网络工具集

在 `user/include/fd.h` 定义 `struct Sockfd`，在 `user/lib/fd.c` 的 `devtab[]` 中注册 `devsock`（`dev_id = 's'`）。从此以后，一个 TCP 连接在 GMOS 用户程序眼里就是一个普通的 `int fd`——直接对其调用 `read(fd, ...)`、`write(fd, ...)`、`close(fd)`、`dup(fd, 1)` 全部天然生效！

> **Exercise EL5.5** 实现 TCP 三次握手核心状态转移（`net/tcp.c`，共 2 空）
> 1. **`(1/2)` `tcp_input` 的 `TCPS_LISTEN` 分支**：收到合法 `SYN` 包时分配空闲子 TCB 置为 `TCPS_SYN_RCVD`，记录 `parent_idx = match` 与四元组，`rcv_nxt = seq + 1`，生成初始序号 `snd_una = next_iss()`（`snd_nxt = snd_una + 1`），调用 `tcp_arm_inflight` 发送 `TCP_SYN | TCP_ACK`；
> 2. **`(2/2)` `tcp_input` 的 `TCPS_SYN_SENT` 分支**：客户端收到匹配的 `SYN|ACK`（`ack == t->snd_nxt`）时，推进 `snd_una` / `rcv_nxt`，切换至 `TCPS_ESTABLISHED`，发送 `TCP_ACK`，并通过 `net_wake_waiter(ws, 0)` 唤醒阻塞在 `connect()` 的客户端！

> **Exercise EL5.6** 实现 `devsock` 的 `sock_read` 与 `sock_write`（`user/lib/sock.c`，共 2 空）
> 1. **`(1/2)` `sock_read`**：将单次读取长度限制在 `NET_MAX_PAYLOAD` 内，在共享页 `netipcbuf` 中填好 `struct Netreq_io` 并调用 `netipc(NETREQ_RECV)`，将收到的字节拷入用户 `buf`；
> 2. **`(2/2)` `sock_write`**：按最多 `NET_MAX_PAYLOAD` 分片循环通过 `NETREQ_SEND` 发送数据（`SOCK_DGRAM` 单次只发一包）。完成后在 4 核 QEMU 中运行 `ifconfig`、`ping`、`testnet` 及 `httpd + httpget + cc` 终极联动验收！

> **Thinking EL5.1**
> 1. 在 `sock_close(struct Fd *fd)` 中，为什么要先判断 `if (pageref(fd) <= 1)` 才向 `net_serv` 发送 `NETREQ_CLOSE`？如果父进程 `accept()` 得到连接 `cfd` 后 `fork()` 出子进程处理请求，父进程随手 `close(cfd)` 时若不检查 `pageref(fd)` 会发生什么？
> 2. 当前 TCP 发送端每次允许 1 个 MSS（1460B）在途等待 ACK。如果要将其扩展为滑动窗口（允许多个 MSS 同时在途），TCB 的发送缓冲区与重传队列需要做哪些改动？

---

## EL05.7 实验正确结果（五实验大满贯联动验收！）

编译并启动 4 核 QEMU：

```bash
make clean && make all
make run SMP=4
```

1. **查看网卡状态与 Ping 网关 `10.0.2.2`**：
   ```text
   [net] virtio-net @ 0xa0007000 (IRQ 7) MAC 52:54:00:12:34:56
   [net] stack ready: IP 10.0.2.15/24, GW 10.0.2.2, DNS 10.0.2.3
   ...
   gmos:/$ ifconfig
   eth0: flags=<UP,BROADCAST,RUNNING>  mtu 1500  irq 7
         ether 52:54:00:12:34:56  (virtio-net-mmio v2)
         inet 10.0.2.15  netmask 255.255.255.0  gateway 10.0.2.2  dns 10.0.2.3
         RX packets 0  bytes 0
         TX packets 0  bytes 0
         PktBuf pool: 128 / 128 free

   gmos:/$ ping -c 4 10.0.2.2
   PING 10.0.2.2 (10.0.2.2): 32 data bytes
   40 bytes from 10.0.2.2: icmp_seq=1 ttl=255 time=1.85 ms
   40 bytes from 10.0.2.2: icmp_seq=2 ttl=255 time=0.11 ms
   40 bytes from 10.0.2.2: icmp_seq=3 ttl=255 time=0.06 ms
   40 bytes from 10.0.2.2: icmp_seq=4 ttl=255 time=0.05 ms
   --- 10.0.2.2 ping statistics ---
   4 packets transmitted, 4 packets received, 0% packet loss
   ```
2. **运行全栈自动化测试 `testnet` 与 DNS 查询**：
   ```text
   gmos:/$ testnet
   testnet: [1/5] checking VirtIO-Net interface & PktBuf pool...
   testnet: [2/5] testing ARP + ICMP Echo to QEMU SLIRP gateway 10.0.2.2...
   testnet: [3/5] testing UDP socket bind/sendto/recvfrom roundtrip...
   testnet: [4/5] testing TCP 3-way handshake, 6000B multi-MSS stream & FIN EOF...
   testnet: [5/5] verifying zero PktBuf leaks...
     PktBuf pool after tests: 128 / 128 free (RX=29 TX=29)
   testnet passed!

   gmos:/$ dns example.com
   example.com -> 93.184.215.14
   ```
3. **五实验终极梦幻联动（SMP + 现代 Shell + ext4 + 原生 `cc` + TCP/HTTP 网络栈）**：
   在后台启动 `httpd &`（此时在宿主机另一个终端敲 `curl http://127.0.0.1:18080/motd` 也能直接拿到 GMOS `/motd`！），然后在 GMOS Shell 里用一条复合命令**通过 HTTP 下载 C 源码、重定向落盘到 ext4、用自研 `cc` 编译成 RV32 ELF 并直接运行**：
   ```text
   gmos:/$ httpd &
   [httpd] listening on 0.0.0.0:80

   gmos:/$ httpget 10.0.2.15 80 /examples/hello.c > /net_hello.c && cc /net_hello.c -o /net_hello && /net_hello over_tcp
   Hello from GMOS native RV32IM cc! (pid=0xd007)
   argc=2: [0]='/net_hello' [1]='over_tcp'
   ```

---

## EL05.8 任务列表

- [ ] **Exercise EL5.1**（`kern/plic.c` & `kern/syscall_all.c`，`1/2`~`2/2`）：补全 PLIC 防电平中断风暴 `plic_handle_irq` 与 `sys_ipc_recv_timeout`
- [ ] **Exercise EL5.2**（`net/pktbuf.c` & `net/virtio_net.c`，`1/2`~`2/2`）：补全 `pkt_push / pkt_pull` 与 VirtIO-Net v2 `virtio_net_poll_rx`
- [ ] **Exercise EL5.3**（`net/arp.c`，`1/2`~`2/2`）：实现非阻塞 ARP 挂起队列 `arp_output_ip` 与解析刷包 `arp_learn`
- [ ] **Exercise EL5.4**（`net/ip.c` & `net/icmp.c`，`1/2`~`2/2`）：实现 IPv4 尾部裁剪分用 `ip_input` 与 ICMP Echo/Ping 延迟唤醒 `icmp_input`
- [ ] **Exercise EL5.5**（`net/tcp.c`，`1/2`~`2/2`）：补全 TCP 被动/主动三次握手状态转移
- [ ] **Exercise EL5.6**（`user/lib/sock.c`，`1/2`~`2/2`）：补全 `devsock` 的 `sock_read / sock_write`，通过 `testnet` 与五实验大满贯联动验收

## EL05.9 实验思考

- **Thinking EL5.1**：`dup / fork` 共享 `Sockfd` 时的引用计数关闭时机，以及单段停等 TCP 向多段滑动窗口的演进设计
