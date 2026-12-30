# Extra Lab 01：多核调度支持（SMP）

> **挖空起始分支**：`el-01`（执行 `git checkout -b my-gmos el-01` 开始实验，用 `grep -rn "Exercise EL1" sbi init include kern` 查看全部 17 处填空）
> **标准答案分支**：`feat/el-01`（卡壳或验收后可执行 `git diff el-01..feat/el-01` 对照全部填空标准答案）

---

## EL01.1 实验目的

1. 理解对称多处理（SMP, Symmetric Multiprocessing）下多核启动与硬件资源隔离的基本原理；
2. 掌握 RISC-V SBI HSM（Hart State Management）多核唤醒协议与每核 CLINT 定时器配置；
3. 理解 Per-CPU 数据结构、每核独立内核栈，以及 `sscratch` 在 U-mode / S-mode 异常切换中的作用；
4. 基于 RISC-V `A`（原子指令）扩展实现自旋锁（Spinlock），并理解关中断嵌套与锁序（Lock Ordering）防死锁机制；
5. 消除单核假设下的内核并发竞态，在 QEMU `-smp 1` / `-smp 2` / `-smp 4` 下稳定运行多核调度与全部 Lab6 测试。

在 Lab1~Lab6 中，我们已经建成了一个完整的单核微内核操作系统。然而现代处理器几乎都是多核的——当你尝试把 QEMU 启动参数加上 `-smp 4` 时，会发现 GMOS 里的许多设计都隐含了“整个系统只有一个 CPU 核心”的前提。本次 Extra Lab 将带你亲手把 GMOS 从单核改造成真正能多核并行执行用户进程的 SMP 内核。

---

## EL01.2 从单核到多核：先找出所有“单核假设”

在动手写代码前，先审视一下目前 `master` 分支上的 GMOS 代码，你能发现至少 6 处单核假设：

1. **指令集缺少原子扩展**：`include.mk` 中的 `-march=rv32im_zicsr` 没有包含 `a`（Atomic），无法使用 `amoswap` / `lr.w` / `sc.w` 实现硬件级原子互斥。
2. **固件只启动了 0 号核**：`sbi/sbi.S` 入口处直接把 `mhartid != 0` 的从核 `park` 掉了，且 M 态只有一份 `mscratch` 异常栈，定时器 `sbi_set_timer` 也写死了 0 号核的 `CLINT mtimecmp (0x02004000)`。
3. **全系统共享同一根内核栈**：`include/stackframe.h` 的 `SAVE_ALL` 每次陷入内核都会 `li sp, KSTACKTOP`。一旦 Hart 0 和 Hart 1 同时进入系统调用或中断，两颗核心会在同一块栈内存上互相踩踏。
4. **单份全局当前状态**：`kern/env.c` 的 `curenv`、`kern/pmap.c` 的 `cur_pgdir`、`kern/syscall_all.c` 的 `_tf_temp`、`kern/sched.c` 的 `static int count` 都是全局变量——多核下每个核必须各自维护一份。
5. **共享数据结构无锁保护**：`page_free_list`、`pages[].pp_ref`、`env_free_list`、`env_sched_list`、`asid_bitmap` 以及串口输出 `printk` 均无互斥保护。
6. **调度器假设“正在运行的进程可以留在就绪队列，且队列永不为空”**：多核下如果把正在运行的进程留在 `env_sched_list`，另一颗核会把它再次取出来同时运行；如果某颗核暂时无进程可跑就 `panic("TAILQ_EMPTY")`，多核系统根本无法存活。

> **Note EL1.1**
> 好消息是：因为 GMOS 是**微内核架构**，磁盘驱动与文件系统全部运行在单个用户进程 `fs_serv`（`envs[1]`）内部，同一时刻最多只会被一颗核调度执行，因此 `fs/` 目录下的代码在本次实验中**一行都不用改**！多客户端在不同核心并发读写文件时，会天然通过内核里加锁保护的 IPC 串行进入 `fs_serv`。

---

## EL01.3 多核 SBI 启动与每核时钟

### 1. 硬件视角：QEMU `virt` 的多核上电

在 QEMU `virt` 机器中以 `-smp N` 启动时，所有 `N` 个核心（Hart `0` ~ `N-1`）都会在 M-mode 同时从 `0x80000000`（`sbi/sbi.S` 的 `_sbi_start`）开始执行。为了避免多个核心在内核页表和物理内存管理器尚未初始化完成时就乱闯，标准 RISC-V 启动采用 **BSP（Boot Strap Processor）+ AP（Application Processor）** 模式：

```text
Hart 0 (BSP)                                Hart 1..N-1 (AP)
────────────                                ────────────────
_sbi_start                                  _sbi_start
  ├─ 初始化 M 态每核栈、mtvec、CLINT、PMP      ├─ 初始化 M 态每核栈、mtvec、CLINT、PMP
  ├─ 标记 sbi_hart_online[0] = 1              ├─ 标记 sbi_hart_online[h] = 1
  └─ mret 跳转到内核 _start (a0=0)             └─ 使能 mie.MSIE，循环 wfi 等待唤醒
        │                                             ▲
  完成 pmap/MMU/env_init/ENV_CREATE                    │
        │                                             │
  调用 SBI_HART_START(h, _start_secondary, h) ────────┘ (写 start_addr + 发 CLINT MSIP)
        │                                             │
  等待 ncpu_online == expected                 mret 跳转到 _start_secondary (a0=h)
        │                                             ├─ 开启 Sv32 MMU (共享 kpgdir)
        │                                             ├─ trap_begin + clock_init
        │                                             ├─ ncpu_online++
  clock_init → schedule(0)                     └─ schedule(0)
```

### 2. 需要了解的两个 CLINT 硬件地址

在 QEMU `virt` 平台，CLINT（Core Local Interruptor）基址为 `0x02000000`：
- **每核软件中断寄存器 MSIP**：`0x02000000 + hartid * 4`，写 `1` 会立即唤醒正在 `wfi` 的目标 Hart，写 `0` 清除挂起；
- **每核定时器比较寄存器 MTIMECMP**：`0x02004000 + hartid * 8`（低 32 位在 `+0`，高 32 位在 `+4`）。在 `sbi_set_timer` 中必须用 `csrr t2, mhartid` 算出当前核对应的偏移 `0x02004000 + (mhartid << 3)`，而不能写死 `0x02004000`。

### 3. 标准 SBI HSM 扩展（`EID = 0x48534D`, `FID = 0`）

遵循 RISC-V SBI v0.2 规范，S 态内核通过 `ecall` 调用 `hart_start`：
- 参数：`a7 = 0x48534D`，`a6 = 0`，`a0 = target_hartid`，`a1 = start_addr`，`a2 = opaque`；
- 返回：`a0 = 0` 表示成功，`< 0` 表示目标核不存在或已启动；
- 被唤醒的从核进入 S 态 `start_addr` 时，寄存器约定为 `a0 = hartid`，`a1 = opaque`。

这样设计的好处是：你的内核代码既能在内置的 `sbi/sbi.S` 上跑，也能无缝运行在官方 OpenSBI 上！

> **Exercise EL1.1** 补全多核 SBI 每核定时器与 HSM 唤醒（`sbi/sbi.S`，共 2 空）
> 在 `el-01` 分支的 `sbi/sbi.S` 中找到 `Exercise EL1.1` 标记（工具链 `-march=rv32ima_zicsr`、QEMU `-smp` 与 `dev_sbi.h` 脚手架已就绪）：
> 1. **`(1/2)` `sbi_set_timer`**：读取 `mhartid` 计算当前核专属的 `CLINT mtimecmp` 地址 `0x02004000 + (mhartid << 3)`，按先写高字 `-1`、再写低字 `a0`、最后写高字 `a1` 的防毛刺顺序写入 64 位比较值；
> 2. **`(2/2)` `sbi_hsm`**：将 `a2` 写入 `sbi_hart_opaque[a0]`，插入 `fence rw, rw`，将 `a1` 发布到 `sbi_hart_start_addr[a0]`，再次 `fence rw, rw`，向目标核 `CLINT MSIP`（`0x02000000 + a0 * 4`）写 `1` 唤醒从核，并在异常栈 `16(sp)` / `20(sp)` 写入返回值 `0` 后跳转 `trap_exit`。

> **Thinking EL1.1**
> 在 `sbi_hsm` 中写入 `sbi_hart_opaque[h]` 和 `sbi_hart_start_addr[h]` 之间为什么要插入 `fence rw, rw`？如果颠倒这两个写入顺序，从核刚被唤醒时可能发生什么现象？

---

## EL01.4 Per-CPU 状态、独立内核栈与异常切换

### 1. 设计 `struct Cpu` 与 `tp` 寄存器约定

我们在 `include/cpu.h` 中为每个核心定义一个 32 字节（2 的幂，方便汇编移位寻址）的 `struct Cpu`：

```c
#define NCPU        4
#define KSTACK_SIZE 16384 // 每核 16 KiB 内核栈，按 16 KiB 对齐

struct Cpu {
    u_int hartid;              // offset 0
    u_long kstack_top;         // offset 4
    struct Env *cpu_env;       // offset 8
    Pde *cpu_pgdir;            // offset 12
    struct Trapframe *tf_temp; // offset 16
    int sched_cnt;             // offset 20
    int ncli;                  // offset 24: 关中断嵌套层数
    int intena;                // offset 28: 首次关中断前的 SIE 状态
};
```

为了尽量减少对原有内核代码的入侵，可以约定：**在 S-mode 内核态执行时，通用寄存器 `tp`（`x4`）始终指向当前核心的 `&cpus[hartid]`**，并在 `include/env.h` 和 `include/pmap.h` 中将原来的全局变量改为宏：

```c
#define curenv    (this_cpu()->cpu_env)
#define cur_pgdir (this_cpu()->cpu_pgdir)
```

### 2. 巧妙的 `sscratch` 双态约定与内核栈 `tp` 恢复

在多核内核中，陷入 `exception_handlers` 的来源有两种：
- **从 U-mode 陷入**（系统调用、缺页、时钟中断）：此时 `sp` 是用户栈指针，且用户程序可能已经改写了 `tp`！
- **从 S-mode 陷入**（某个核正在 `cpu_idle_enter` 中执行 `wfi` 时收到时钟中断）：此时 `sp` 已经是当前核的内核栈。

如何用极少的汇编指令同时正确处理这两种情况？采用经典的 **`sscratch` 零/非零哨兵约定**：
- **U-mode 运行时**：`sscratch == this_cpu->kstack_top`（非零）；
- **S-mode 运行时**：`sscratch == 0`。

此外，将每核内核栈数组 `kstacks[NCPU][KSTACK_SIZE]` 按 `KSTACK_SIZE`（16 KiB）对齐，启动时在每核栈顶高地址的最后 4 字节（`stack_top - 4`）存入该核的 `struct Cpu *` 指针，把 `stack_top - 16` 作为 `kstack_top`。于是 `SAVE_ALL` 只需三步：

1. **区分来源并切栈**：
   ```asm
   csrrw sp, sscratch, sp   # 若来自 U 态: sp=kstack_top(非0), sscratch=user_sp
   bnez  sp, 1f             # 若来自 S 态: sp=0, sscratch=kern_sp
   csrrw sp, sscratch, sp   # 来自 S 态则换回: sp=kern_sp, sscratch=0
   1:
   ```
2. **保存寄存器与原 `sp`，并清零 `sscratch`**：
   - 将 `x0~x31` 存入 `Trapframe`；
   - 若 `sscratch != 0`，原 `sp` 就是 `sscratch`；若 `sscratch == 0`，原 `sp` 是 `sp + TF_SIZE`；写入 `TF_REG2(sp)` 与 `TF_SSCRATCH(sp)`；
   - 执行 `csrw sscratch, zero`，标志当前已进入 S-mode。
3. **无条件恢复当前核的 `tp`**：
   因为内核栈按 `KSTACK_SIZE`（`0x4000`）对齐，无论 `sp` 此时停在该核内核栈的哪一层，`(sp & ~(KSTACK_SIZE - 1)) + KSTACK_SIZE - 4` **永远**指向该核栈顶存放的 `struct Cpu *`，直接 `lw tp, 0(t0)` 即可恢复！

而返回 U-mode（`RESTORE_SOME`）时则严格相反：
- 把 `CPU_KSTACK_TOP(tp)` 写回 `sscratch`（为下一次 U 态陷入布防）；
- 清除 `sstatus.SPP`（确保 `sret` 回到 U 态）；
- 恢复 `x31..x3`、`x1`，**最后一条指令执行 `lw x2, TF_REG2(sp)` 恢复用户 `sp`**，紧接着 `sret`！

> **Exercise EL1.2** 补全从核汇编启动入口 `_start_secondary`（`init/start.S`，共 1 空）
> 参照 `init/start.S` 上方已给出的主核 `_start` 实现 `_start_secondary`：根据 SBI HSM 传入的 `a0`（`hartid`）计算 `tp = &cpus[a0]` 并写入 `CPU_HARTID(tp)`，定位该核的 16 KiB 内核栈顶 `kstacks + (a0 + 1) * KSTACK_SIZE`，在 `-4(stack_top)` 存入 `tp` 供 `SAVE_ALL` 恢复，设置 `sp = stack_top - 16` 并存入 `CPU_KSTACK_TOP(tp)`，清零 `sscratch = 0`，最后跳转到 `riscv_secondary_init`。

> **Exercise EL1.3** 补全 `sscratch` 双态切栈、`tp` 恢复与每核空转（`include/stackframe.h` & `kern/exec.S`，共 4 空）
> 1. **`(1/4)` `SAVE_ALL` 顶部（`include/stackframe.h`）**：用 `csrrw sp, sscratch, sp` 交换栈指针；若交换后 `sp == 0`（说明陷入前已在 S-mode），再换回原内核 `sp`；
> 2. **`(2/4)` `SAVE_ALL` 中部（`include/stackframe.h`）**：执行 `csrw sscratch, zero` 标记已进入 S-mode，并从 `(sp & ~(KSTACK_SIZE - 1)) + KSTACK_SIZE - 4` 读出当前核的 `tp`；
> 3. **`(3/4)` `RESTORE_SOME`（`include/stackframe.h`）**：返回 U-mode 前将 `CPU_KSTACK_TOP(tp)` 装填回 `sscratch`；
> 4. **`(4/4)` `cpu_idle_enter`（`kern/exec.S`）**：重置 `sp` 为参数 `a0`（`kstack_top`）、置 `sscratch = 0`、置位 `sstatus.SIE` 开启中断，然后循环执行 `wfi`。

> **Thinking EL1.2**
> 1. 为什么在 `RESTORE_SOME` 里必须把 `lw x2, TF_REG2(sp)` 放在所有 `lw` 指令的最后？RISC-V 的 `lw x2, offset(x2)` 会不会有自覆盖的风险？
> 2. 如果 `cpu_idle_enter` 不重置 `sp = kstack_top`，而是在 `schedule()` 末尾直接开中断 `wfi`，持续空转 10000 次时钟中断后会发生什么？

---

## EL01.5 自旋锁与中断嵌套

在多核内核里，自旋锁（Spinlock）是保护共享链表与状态机的最基本原语。但写内核自旋锁有一个著名的**死锁陷阱**：

> 假设 Hart 0 持有 `sched_lock` 时突然来了一次时钟中断，中断处理函数 `handle_time_int` 调用 `schedule(0)` 再次尝试获取 `sched_lock`——Hart 0 就会永远自旋等待自己释放锁，立刻死锁！

因此，任何内核自旋锁都必须做到**持锁期间关闭本核中断**：
- `push_off()`：记录首次关中断前的 `sstatus.SIE` 到 `this_cpu()->intena`，关闭 `SIE`，并将 `this_cpu()->ncli++`；
- `pop_off()`：将 `this_cpu()->ncli--`，**仅当 `ncli == 0` 且 `intena == 1` 时**才重新打开 `SIE`（这样连续获取两把锁再依次释放时，不会在释放第一把锁时过早开中断！）；
- `spin_lock(lk)`：先 `push_off()`，检查不可重入（若 `spin_holding(lk)` 则 `panic`），再用 `__sync_lock_test_and_set(&lk->locked, 1)`（编译为 RV32A `amoswap.w.aq`）自旋抢锁，成功后记录 `lk->cpu = cpuid()`；
- `spin_unlock(lk)`：校验 `spin_holding(lk)`，置 `lk->cpu = -1`，调用 `__sync_lock_release(&lk->locked)`，最后 `pop_off()`。

为了杜绝多把锁之间的 AB-BA 死锁，全内核约定严格的**全局锁序**：
```text
sched_lock  ──►  pmap_lock  ──►  console_lock
```
任何代码路径都只允许按从左到右的顺序嵌套加锁，绝不允许反向获取。

> **Exercise EL1.4** 实现关中断嵌套与自旋锁（`kern/cpu.c` & `kern/spinlock.c`，共 4 空）
> 1. **`(1/4)` & `(2/4)`（`kern/cpu.c`）**：实现 `push_off()` 与 `pop_off()`，维护当前核的 `ncli` 与 `intena`；
> 2. **`(3/4)` & `(4/4)`（`kern/spinlock.c`）**：实现 `spin_lock()`（先 `push_off`、防重入 `panic`、`__sync_lock_test_and_set` 抢锁、内存屏障、记录 `lk->cpu`）与 `spin_unlock()`（校验持锁、重置 `lk->cpu = -1`、`__sync_lock_release` 放锁、最后 `pop_off`）。

> **Thinking EL1.3**
> 为什么 `push_off()` 必须使用嵌套计数器 `ncli`，而不是简单地在 `spin_lock` 里关中断、`spin_unlock` 里无条件开中断？请举一个 GMOS 中同时持有两把锁的具体调用场景。

---

## EL01.6 保护内核共享子系统与消除并发竞态

把单核内核改成多核，最容易漏掉的不是“加锁”，而是**临界区边界切错导致的隐蔽竞态**。下面逐个模块说明：

### 1. 内存管理与 `printk`（`kern/pmap.c`、`kern/printk.c`）
- `kern/pmap.c` 中 `page_insert` 内部会调 `page_remove` 和 `pgdir_walk`（进而调 `page_alloc`），而 `page_remove` 又会调 `page_lookup` 和 `page_decref`（进而调 `page_free`）。如果每个函数都直接 `spin_lock(&pmap_lock)`，会立刻触发重入死锁！
  - **做法**：将核心逻辑抽为静态内部函数 `*_locked`（假定调用方已持有 `pmap_lock`），对外公开的 `page_alloc`、`page_free`、`page_decref`、`page_lookup`、`page_remove`、`page_insert` 统一负责加解锁；
  - 新增 `riscv_mmu_enable_secondary()` 供从核复用 `kpgdir` 开启 Sv32 MMU。
- `kern/printk.c` 与 `sys_putchar` / `sys_print_cons` / `sys_cgetc` 用 `console_lock` 保护（`printk` 中用 `if (!spin_holding(&console_lock))` 避免 `panic` 打印时自死锁）。

### 2. 三个必须特别注意的多核竞态（重点！）

1. **`env_free()` 释放自身页目录前必须先切回 `kpgdir`**
   当进程调用 `exit()` 销毁自己时，`satp` 仍然指向自己的 `e->env_pgdir`。如果在多核下直接释放 `e->env_pgdir` 物理页，另一颗核可能立刻通过 `page_alloc()` 抢走这一页并 `memset` 清零，导致本核后续取指/访存崩毁！必须先在 `sched_lock` 下置 `curenv = NULL; cur_pgdir = kpgdir; pgdir_refresh();`，再释放用户页与页目录。
2. **`sys_ipc_recv()` 必须先保存 `env_tf`、再发布 `env_ipc_recving = 1`**
   如果在 `env_tf` 保存完成之前就置了 `env_ipc_recving = 1` 并释放 `sched_lock`，另一颗核上的发送方会立刻把本进程唤醒放进 `env_sched_list`，第三颗核可能立刻开始运行它——此时本核还没把寄存器现场存完！正确顺序是：先保存 `e->env_tf = *this_cpu()->tf_temp; e->env_tf.regs[10] = 0;`，再持 `sched_lock` 设置 `env_ipc_recving = 1`、`env_status = ENV_NOT_RUNNABLE`、`env_cpu = -1`、`this_cpu()->cpu_env = NULL` 并切回 `kpgdir`，释放锁后再 `schedule(1)`。
3. **`sys_ipc_try_send()` 必须先 `page_insert()`，再把目标进程插入 `env_sched_list`**
   原单核代码先设置 `e->env_status = ENV_RUNNABLE` 并插入调度队列，最后才做 `page_insert`。多核下另一颗核可能在 `page_insert` 完成前就把 `e` 调度起来访问尚未映射的 IPC 页面！必须在持有 `sched_lock` 期间先完成 `page_insert`（满足 `sched_lock → pmap_lock` 锁序），最后再唤醒目标进程。

> **Exercise EL1.5** 补全物理内存页映射加锁与从核 MMU 激活（`kern/pmap.c`，共 2 空）
> 1. **`(1/2)` `page_insert()`**：参照 `page_alloc` / `page_free`，用 `pmap_lock` 保护内部 `page_insert_locked()` 调用；
> 2. **`(2/2)` `riscv_mmu_enable_secondary()`**：将从核的 `cur_pgdir` 指向共享的 `kpgdir`，置位 `sstatus` 的 `SSTATUS_SUM`，并调用 `pgdir_refresh()` 开启 Sv32 分页。

> **Exercise EL1.6** 消除 `env_free` 与跨核 IPC 的三处并发竞态（`kern/env.c` & `kern/syscall_all.c`，共 3 空）
> 1. **`(1/3)` `env_free()`（`kern/env.c`）**：在 `sched_lock` 下等待目标进程离开其它核心、将其移出 `env_sched_list`；若销毁的是 `curenv` 自身，必须在释放锁与销毁页目录前先置 `curenv = NULL; cur_pgdir = kpgdir; pgdir_refresh();`！
> 2. **`(2/3)` `sys_ipc_recv()`（`kern/syscall_all.c`）**：先将 `*this_cpu()->tf_temp`（且 `regs[10] = 0`）保存到 `e->env_tf`，再加 `sched_lock` 发布 `env_ipc_recving = 1`、置 `ENV_NOT_RUNNABLE` / `env_cpu = -1`、切回 `kpgdir`，解锁后调用 `schedule(1)`；
> 3. **`(3/3)` `sys_ipc_try_send()`（`kern/syscall_all.c`）**：在 `sched_lock` 下校验接收状态后，**先**完成 `srcva != 0` 时的 `page_lookup` + `page_insert` 物理页映射，**最后**再填写 `env_ipc_*` 并将接收方置为 `ENV_RUNNABLE` 插入 `env_sched_list`。

> **Thinking EL1.4**
> 在 `sys_ipc_try_send` 中，如果发送方（Hart 0）把一个物理页映射到了接收方（即将被 Hart 1 调度）的 `e->env_ipc_dstva`，Hart 1 上会不会残留旧的 TLB 条目？请结合 `env_run()` 与 `pgdir_refresh()` 的实现说明原因。

---

## EL01.7 多核调度器与每核 Idle

### 1. 为什么用 `env_cpu` 而不是新增 `ENV_RUNNING` 状态？

在很多教材里，多核调度会把正在运行的进程状态改成 `ENV_RUNNING`。但如果你翻看 `user/testpiperace.c` 第 53 行，会发现原版课程测试里有这样一句代码：

```c
while (kid->env_status == ENV_RUNNABLE) {
    dup(p[0], 10);
}
```

如果把运行中进程的 `env_status` 改成了 `ENV_RUNNING`，官方 `testpiperace` 会立刻误判子进程已经阻塞而提前退出循环！因此我们可以保持 `env_status == ENV_RUNNABLE` 的外部语义不变，用 `env_cpu` 区分“在队列里等”还是“正在某核上跑”：

- **调度队列不变式**（受 `sched_lock` 保护）：
  - `e` 在 `env_sched_list` 中 $\iff$ `e->env_status == ENV_RUNNABLE && e->env_cpu == -1`
  - `e` 正在 Hart `h` 上运行 $\iff$ `e->env_status == ENV_RUNNABLE && e->env_cpu == h`

这样一来，**没有任何两个核心能同时选中同一个 `Env`**，同时 100% 兼容原有所有用户态测试程序，用户程序还能直接通过只读的 `env->env_cpu` 观察自己当前跑在几号核上！

### 2. 多核 `schedule()` 流程

```text
spin_lock(&sched_lock)
  ├── 若 yield==0 && sched_cnt>0 && e 可继续运行 → unlock → env_run(e)
  ├── 若原 e 仍为 ENV_RUNNABLE → 置 e->env_cpu = -1，插回 env_sched_list 尾部
  ├── 置 cpu->cpu_env = NULL
  ├── 若 env_sched_list 为空 → 切回 kpgdir → unlock → cpu_idle_enter(kstack_top)
  └── 否则取队头 e → 移出队列 → e->env_cpu = hartid, cpu->cpu_env = e, sched_cnt = e->env_pri
        → unlock → env_run(e)
```

> **Exercise EL1.7** 实现多核时间片轮转调度器（`kern/sched.c`，共 1 空）
> 完成 `kern/sched.c` 中的 `schedule(int yield)`：在 `sched_lock` 保护下扣减 `cpu->sched_cnt`、维护 `e in env_sched_list <==> ENV_RUNNABLE && env_cpu == -1` 不变式；当就绪队列为空时切回 `kpgdir`、释放 `sched_lock` 并调用 `cpu_idle_enter(cpu->kstack_top)` 进入低功耗等待。
>
> *注：多核并行测试程序 `user/testsmp.c` 已随 `el-01` 分支提供，完成以上 7 组填空后可直接编译运行 `testsmp` 检验你的多核内核！*

> **Thinking EL1.5**
> 1. 在多核下运行 `user_fstest`（仅创建 `fstest` + `fs_serv`）与单核下有什么行为差异？提示：以前 `fstest` 退出后 `env_sched_list` 为空会触发 `panic`，现在呢？
> 2. 当前设计采用单把全局 `sched_lock` + 全局就绪队列 `env_sched_list`。当核心数扩展到 64 核时，这种设计会遇到什么瓶颈？Linux/xv6 或现代调度器通常如何优化？

---

## EL01.8 实验正确结果

分别在 1 核、2 核、4 核下编译并启动 GMOS：

```bash
make clean && make all
make run SMP=4
```

正常启动时应看到所有核心依次上线：

```text
Starting on Hart 0...
Memory size: 65536 KiB. Number of pages: 16384
...
SMP: Hart 1 online.
SMP: Hart 2 online.
SMP: Hart 3 online.
SMP: 4 hart(s) online.
FS is running
...
MOS Shell 2024
```

进入 Shell 后运行 `testsmp` 及全部 Lab6 回归测试，在 `-smp 1`、`-smp 2`、`-smp 4` 下均应 100% 通过：

```text
$ testsmp
testsmp: allocating shared stats page...
testsmp: spawning 4 worker processes...
testsmp: worker 0 (env 00003805) finished on hart_mask=0x8
testsmp: worker 1 (env 00004006) finished on hart_mask=0x4
testsmp: worker 2 (env 00004805) finished on hart_mask=0x8
testsmp: worker 3 (env 00005006) finished on hart_mask=0x4
testsmp: all 4 workers verified! active hart_mask=0xc atomic_cnt=52
testsmp passed!
```

以及回归检查：
- `cat motd | num`：多级管道输出完整无乱码；
- `echo smp works > smp.txt` + `cat smp.txt`：并发环境下文件写入与读取正常；
- `testpipe`：`pipe tests passed`；
- `testpiperace`：`race didn't happen`（多核并行跑得比单核更快，且无假关闭竞态）；
- `testptelibrary`：`fork` 与 `spawn` 均通过；
- `halt`：正常关机退出。

---

## EL01.9 任务列表

- [ ] **Exercise EL1.1**（`sbi/sbi.S`，`1/2`~`2/2`）：补全每核 `CLINT mtimecmp` 定时器与 SBI HSM `hart_start` 唤醒
- [ ] **Exercise EL1.2**（`init/start.S`）：补全从核启动入口 `_start_secondary`
- [ ] **Exercise EL1.3**（`include/stackframe.h` & `kern/exec.S`，`1/4`~`4/4`）：补全 `SAVE_ALL`、`RESTORE_SOME` 与 `cpu_idle_enter`
- [ ] **Exercise EL1.4**（`kern/cpu.c` & `kern/spinlock.c`，`1/4`~`4/4`）：实现 `push_off / pop_off` 与自旋锁 `spin_lock / spin_unlock`
- [ ] **Exercise EL1.5**（`kern/pmap.c`，`1/2`~`2/2`）：补全 `page_insert` 加锁保护与 `riscv_mmu_enable_secondary`
- [ ] **Exercise EL1.6**（`kern/env.c` & `kern/syscall_all.c`，`1/3`~`3/3`）：消除 `env_free`、`sys_ipc_recv`、`sys_ipc_try_send` 多核竞态
- [ ] **Exercise EL1.7**（`kern/sched.c`）：实现多核 `schedule()`，并在 `-smp 1 / 2 / 4` 下通过 `testsmp` 与全部 Lab6 回归测试

## EL01.10 实验思考

- **Thinking EL1.1**：SBI HSM 唤醒从核时的内存屏障与写序问题
- **Thinking EL1.2**：`RESTORE_SOME` 中 `lw x2, TF_REG2(sp)` 的执行语义与 `cpu_idle_enter` 重置内核栈的必要性
- **Thinking EL1.3**：自旋锁为何需要关中断嵌套计数 `ncli`
- **Thinking EL1.4**：跨核 IPC 传页与 TLB 一致性分析
- **Thinking EL1.5**：多核 Idle 语义变化与全局调度队列的扩展性瓶颈
