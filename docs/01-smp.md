# M1：多核调度支持（SMP）开发设计

## 1. 目标

让 GMOS 在 QEMU `virt` 平台以 `-smp 2` / `-smp 4` 稳定运行：
- 多核（Hart 0..N-1）均可正常引导、开启 Sv32 MMU、独立响应时钟中断；
- 内核所有共享数据结构具备自旋锁并发保护，无竞态与死锁；
- 同一用户进程不会被两个核同时调度，多核可并行运行多个用户进程；
- 任一核无任务可跑时进入各自的 `idle`（`wfi`），不再触发 `TAILQ_EMPTY` panic。

---

## 2. 现有单核瓶颈清单

| 模块 | 当前实现 | 多核冲突点 |
| :--- | :--- | :--- |
| 指令集 (`include.mk`) | `-march=rv32im_zicsr` | 缺少 `A` 扩展，无 `amoswap` / `lr.w` / `sc.w` |
| SBI 固件 (`sbi/sbi.S`) | 非 0 号核直接 `park`，单 `mscratch` 栈，固定 `CLINT 0x02004000` | 从核无法启动，M 态异常栈与定时器寄存器会互相覆盖 |
| 异常入口 (`include/stackframe.h`) | `li sp, KSTACKTOP` 固定单一内核栈 | 两核同时陷入内核立即踩栈 |
| 全局状态 (`kern/env.c`, `pmap.c`, `syscall_all.c`) | 全局 `curenv`、`cur_pgdir`、`_tf_temp` | 跨核互相覆写当前进程与 trapframe 指针 |
| 进程状态 (`include/env.h`, `kern/sched.c`) | 仅有 `FREE / RUNNABLE / NOT_RUNNABLE` | 运行中进程仍留在 `env_sched_list`，会被另一核重复调度 |
| TLB 刷新 (`kern/pmap.c`) | `tlb_invalidate` 仅执行本核 `sfence.vma` | 跨核修改/解除映射（COW/IPC/`unmap`/`env_free`）时他核残留陈旧 TLB，物理页复用后触发 UAF |
| IPC 唤醒时序 (`kern/syscall_all.c`) | `sys_ipc_try_send` 先置 `RUNNABLE` 入队、后 `page_insert` | 多核下接收进程可能被另一核抢先调度，访问尚未完成映射的 `dstva` |
| 共享资源无锁 | `page_free_list`、`env_free_list`、`env_sched_list`、`asid_bitmap`、`printk` | 并发分配/释放链表损坏、引用计数 `pp_ref` 竞态、串口输出乱码 |

---

## 3. 核心设计方案

### 3.1 ISA 与自旋锁
- `include.mk` 升级为 `-march=rv32ima_zicsr`。
- 新增 `include/spinlock.h` 与 `kern/spinlock.c`：
  - 基于 `__sync_lock_test_and_set` / `amoswap.w.aq` 与 `__sync_lock_release` / `amoswap.w.rl` 实现不可重入自旋锁；
  - `spin_lock_irqsave` / `spin_unlock_irqrestore`：加锁前关闭当前核 `sstatus.SIE`（防止同核关锁期间触发时钟中断导致自死锁），记录锁嵌套深度，全部释放后恢复中断；
  - 拆分细粒度锁（严格按调用链顺向加锁以防死锁）：
    1. `env_lock`：保护 `env_free_list`、`asid_bitmap`、`envs[]` 生命周期与 IPC 字段；
    2. `pmap_lock`：保护 `page_free_list`、`pages[].pp_ref` 与页表读写修改；
    3. `sched_lock`：保护 `env_sched_list` 与 `env_status` 就绪/运行状态切换；
    4. `console_lock`：保护 `printk` / `sys_print_cons` 串口输出完整行。
  - 锁序说明：`env` / `syscall` 层操作（如 `env_alloc`、`env_free`、`sys_ipc_try_send`）总是由外向内依次请求 `env_lock -> pmap_lock` 或 `env_lock -> sched_lock`，而时钟中断 `schedule()` 仅请求 `sched_lock`，任意持锁路径均可安全调用 `printk`（`console_lock`），全程无锁序反转。

### 3.2 每核结构（Per-CPU）与内核栈布局
- 定义 `NCPU`（默认 4）：
  ```c
  struct Cpu {
      u_int hartid;
      struct Env *curenv;
      Pde *cur_pgdir;
      struct Trapframe *tf_temp;
      u_long kstack_top;
      int ncli;       // 关中断嵌套计数
      int intena;     // 首次关中断前的 SIE 状态
      int sched_cnt;  // 当前时间片剩余计数（原 schedule 中 static count）
  };
  extern struct Cpu cpus[NCPU];
  ```
- **内核态 `tp` 寄存器约定**：
  - 每个 Hart 在 `start.S` 启动时将 `&cpus[hartid]` 写入 `tp`（或由 `sscratch` 交换 per-CPU 内核栈指针）；
  - 注意用户态可能修改 `tp`，因此在异常入口 `SAVE_ALL` 中需通过 `sscratch` 恢复当前核的内核栈顶（每核 `kstack_top` 底部存放 `struct Cpu *` 或在返回用户态前将 `kstack_top` 写回 `sscratch`！）；
  - 这样 `SAVE_ALL` 变为标准 RISC-V S-mode 惯用法：
    - U 态陷入：`csrrw sp, sscratch, sp` 直接换入本核内核栈，原用户 `sp` 自动进 `sscratch`；
    - 返回 U 态：`RESTORE_SOME` 恢复后将本核 `kstack_top` 写回 `sscratch`（保证下次陷入仍是本核栈）。
- **每核内核栈地址**：
  - `kernel.lds` 在 `0x80500000 ~ 0x805F0000` 区间（或独立 `.kstacks` 段）为每核分配 16 KiB 内核栈，彻底远离 `bss_end`（`~0x803DC000`）。

### 3.3 多核 SBI 固件：启动、定时器与 CLINT `msip` 核间中断
- **双固件无缝兼容**：内核侧统一使用 RISC-V SBI v0.2+ 标准扩展接口（`HSM` / `IPI` / `RFENCE`），既可直接运行在宿主机自带的 32 位 OpenSBI 上，也可运行在仓库内置的 `sbi/sbi.S` 上，内核代码零分叉。
- 升级内置 `sbi/sbi.S`：
  - **每核独立 M 态栈与定时器**：每个 Hart 拥有独立的 4 KiB M-mode 栈（`_sbi_stacks + (hartid + 1) * 4096`）写入各自的 `mscratch`，并开启 `mie.MSIE`（bit 3，接收 M 态核间软件中断）；`CLINT mtimecmp` 按核索引 `0x02004000 + hartid * 8`（低 32 位）与 `+ 4`（高 32 位）。
  - **M 态每核邮箱（`struct sbi_ipi_data[NCPU]`）**：配合 `CLINT msip`（`0x02000000 + hartid * 4`）传递跨核参数：
    - `boot_addr` / `boot_opaque`：从核启动入口与参数（`a0 = hartid, a1 = opaque`）；
    - `ipi_ops`（原子位图）：`IPI_OP_SMODE`（bit 0，向 S 态注入 `mip.SSIP`）与 `IPI_OP_TLB`（bit 1，执行 M 态 `sfence.vma`）；
    - `tlb_va` / `tlb_asid`：待刷新的虚址与 ASID（多请求并发时使用单把 M 态 `rfence_lock` 串行化邮箱写入与 ACK 等待）。
  - **实现 3 个多核 SBI 扩展**（并在 `include/drivers/dev_sbi.h` 封装调用宏）：
    1. `SBI_HSM`（`EID = 0x48534D, FID = 0` `sbi_hart_start`）：上电后非 0 号核在 M 态开 `MSIE` 执行 `wfi` 驻留；待 Hart 0 完成 `pmap` / `riscv_mmu_enable` / `env_init` / 初始进程创建后，调用 `sbi_hart_start` 写目标核邮箱并置位 `CLINT msip` 唤醒从核 `mret` 进入 S 态从核初始化入口（启用 Sv32 MMU、设 `stvec`、开 `STIE | SSIE` 并进入 `schedule`）；
    2. `SBI_IPI`（`EID = 0x735049, FID = 0` `sbi_send_ipi`）：置位目标核 `IPI_OP_SMODE` 并触发 `CLINT msip`，目标核陷入 M 态清零 `msip` 后置位 `mip.SSIP`（bit 1）转发给 S 态；
    3. `SBI_RFENCE`（`EID = 0x52464E43, FID = 1/2` `remote_sfence_vma` / `remote_sfence_vma_asid`）：跨核同步刷新 TLB（详见 3.5 节）。

### 3.4 进程状态机、IPC 时序与调度器改造
- `include/env.h` 新增 `ENV_RUNNING` 状态：
  - 不变式：`e` 在 `env_sched_list` 中 **当且仅当** `e->env_status == ENV_RUNNABLE`；
  - 调度器在 `sched_lock` 下摘取队头 `e` 后立即将其从 `env_sched_list` 移除并将状态设为 `ENV_RUNNING`，释放 `sched_lock` 再 `env_run(e)`；
  - 进程被抢占或 `sys_yield` 时，在持有 `sched_lock` 下保存 `env_tf`、将状态改回 `ENV_RUNNABLE` 并插回 `env_sched_list` 尾部。
- **跨核 IPC 与进程销毁竞态防护**：
  - `sys_ipc_try_send`：在 `env_lock` 保护下校验 `env_ipc_recving`、写入消息字段，并**先完成共享页 `page_insert`（`pmap_lock`）**，最后才获取 `sched_lock` 将接收进程置为 `ENV_RUNNABLE` 插入 `env_sched_list`，防止另一核在共享页映射完成前抢先运行接收进程；
  - `sys_ipc_recv`：在 `env_lock` + `sched_lock` 下原子设置 `env_ipc_recving = 1` 与 `ENV_NOT_RUNNABLE` 并保存 `env_tf`，避免发送核在接收核尚未切出前提前唤醒它；
  - `sys_env_destroy`：若父进程尝试销毁正在另一核上处于 `ENV_RUNNING` 的子进程，将其标记为待销毁（或发送 IPI 促使其陷入内核后自行回收），禁止直接释放他核正在使用的页表与 `Env`。
- **每核 Idle 机制**：
  - 当 `env_sched_list` 为空时，不再 `panic`，而是释放 `sched_lock`、开启本核 S 态中断（`STIE | SSIE`）执行 `wfi`，等待下一次时钟中断或另一核发来的唤醒 IPI（`Makefile` 仍保留 `halt` 关机能力）。

### 3.5 跨核 IPI 与无死锁 TLB Shootdown
- **两段式 `tlb_invalidate(asid, va)`（`kern/pmap.c`）**：
  - 先在本核执行 `tlb_out(asid, va)`（本地 `sfence.vma`）；
  - 当多核已上线（`online_cpus > 1`）时，构造除本核外的在线核掩码，调用 `sbi_remote_sfence_vma_asid` 同步刷新远端核 TLB，确保在 `page_remove` / `page_free` 返回并复用物理页前，所有核上的陈旧映射均已失效。
- **无死锁与防 UAF 保证**：
  1. **M 态无视 S 态关中断**：`MSIP`（bit 3）保留在 M 态（不在 `mideleg` 中）。根据 RISC-V 特权规范，目标核运行在 S/U 态时 M 态中断始终全局使能——即使目标核正持有 `sched_lock` 或在 `sstatus.SIE == 0` 下自旋等待 `pmap_lock`，也能立即响应 `msip` 陷入 M 态执行 `sfence.vma` 并回写完成标志，不会阻塞持有 `pmap_lock` 的发起核；
  2. **M 态等待自轮询防互锁**：若两核几乎同时调用 `SBI_RFENCE` 进入 M 态（此时 `mstatus.MIE == 0`），M 态在等待目标核 ACK 的循环内会主动轮询本核的 `msip` / `IPI_OP_TLB` 邮箱并就地处理，彻底避免双核互等死锁。
- **S 态调度唤醒 IPI（`SSIP`, `scause = 0x80000001`）**：
  - 各核初始化时在 `sie` 中同时使能 `STIE`（bit 5）与 `SSIE`（bit 1）；
  - 当 `sys_ipc_try_send`、`sys_set_env_status` 等操作使新进程进入 `ENV_RUNNABLE` 且存在处于 `idle` 的核时，调用 `sbi_send_ipi` 立即唤醒空闲核；
  - `kern/traps.c` 新增 `case 0x1`（Supervisor software interrupt）：清除 `sip.SSIP`（`csrc sip, 2`），若当前核无运行进程（`curenv == NULL`）则立即进入 `schedule(0)`。

---

## 4. 涉及文件

- 修改：`include.mk`、`Makefile`、`kernel.lds`、`sbi/sbi.S`、`sbi/sbi.lds`、`init/start.S`、`init/init.c`
- 修改：`include/env.h`、`include/stackframe.h`、`include/drivers/dev_sbi.h`、`kern/exec.S`、`kern/env.c`、`kern/sched.c`、`kern/pmap.c`、`kern/traps.c`、`kern/syscall_all.c`、`kern/printk.c`、`kern/kclock.c`
- 新增：`include/spinlock.h`、`kern/spinlock.c`、`include/cpu.h`、`kern/cpu.c`、`user/testsmp.c`

---

## 5. 验收标准

1. `qemu-system-riscv32 -smp 2` 与 `-smp 4` 均能正常启动所有核并打印各核上线日志；
2. 新增多核压测程序 `testsmp` 与调度不变量校验：
   - 同时 `fork` 多个计算/COW/IPC/共享页映射解绑/文件读取进程，压测跨核调度与远程 `sfence.vma` TLB 同步；
   - 校验多核调度双不变量（任意时刻同一 `env_id` 不会被两核同时置为 `ENV_RUNNING`，同一核不会重叠运行两进程）、各核调度负载均衡性、无死锁、无内存损坏且物理页全部正确回收；
3. 原有全部 Lab4/Lab5/Lab6 测试（`pingpong`、`fstest`、`testpipe`、`testpiperace`、`testptelibrary`、`sh` 多级管道）在 `-smp 2` / `-smp 4` 下 100% 通过。
