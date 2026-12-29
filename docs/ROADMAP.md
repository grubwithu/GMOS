# GMOS 演进开发路线图

本文档记录 GMOS 在完成 BUAA MOS Lab1~Lab6（RISC-V 32 / Sv32 / QEMU virt）后的下一阶段演进计划与详细设计，分为 5 个独立可验证的里程碑。

## 总体进度

| 阶段 | 任务 | 状态 | 设计文档 | 核心产出 |
| :--- | :--- | :--- | :--- | :--- |
| **M1** | 多核调度支持（SMP） | `[ ] 待开始` | [01-smp.md](01-smp.md) | `rv32ima_zicsr`、自旋锁、per-CPU 状态、多核 SBI 与跨核 IPI/TLB 同步、2~4 核抢占调度 |
| **M2** | 更现代化的 Shell | `[ ] 待开始` | [02-shell.md](02-shell.md) | 控制台原始模式、ANSI 行编辑/历史/Tab 补全、退出码与 `&&`/`||`、`cd`/`pwd`、常用 Unix 工具集、`malloc/free` |
| **M3** | 现代化 ext4 文件系统 | `[ ] 待开始` | [03-ext4.md](03-ext4.md) | 纯 C ext4 驱动（兼容 `mkfs.ext4`）、Extent Tree 读写、目录/文件增删改查、块缓存与 4KB VirtIO I/O |
| **M4** | 极简教学级 `cc` 编译器 | `[ ] 待开始` | [04-cc.md](04-cc.md) | 类 `c4` 体量的 RV32 C 子集编译器，直接在 GMOS 内生成可运行的 ELF32 可执行文件 |
| **M5** | 微内核最小网络栈 | `[ ] 待开始` | [05-net.md](05-net.md) | `virtio-net` + PLIC 中断、纯 C `net_serv`（ARP/IPv4/ICMP/UDP/TCP）、`devsock` Socket 接口与 `ping`/`httpget`/`httpd` |

---

## 阶段依赖关系

```text
M1: SMP 多核调度
  └─► 提供稳定的多核并发执行底座（自旋锁、每核 idle、ENV_RUNNING）
        │
        ▼
M2: 现代 Shell + 用户态基础设施
  └─► 补齐 malloc/free、进程退出码（exit/waitpid）、CWD、常用文件工具
        │
        ▼
M3: 纯 C ext4 文件系统
  └─► 替换原有 MOS 简易文件系统，直接挂载宿主机 mkfs.ext4 生成的标准镜像
        │
        ▼
M4: 极简 RV32 cc 编译器
  └─► 依托 ext4 持久化源码/产物 + 现代 Shell 编辑执行 + malloc 动态堆，实现宿内编译运行 C 程序
        │
        ▼
M5: 微内核最小网络栈（TCP/IP + Socket）
  └─► 独立 net_serv 服务 + devsock 文件描述符集成，与 ext4 / Shell / cc 联动（拉取源码本地编译、对外提供 HTTP 服务）
```

---

## 当前系统关键约束（设计基线）

- **架构与 ABI**：`rv32im_zicsr`（M1 起升级为 `rv32ima_zicsr`）、`ilp32`、Sv32 二级页表。
- **物理内存布局（64 MiB）**：
  - `0x80000000 ~ 0x801FFFFF`：OpenSBI / 内置 `sbi/sbi.S` M-mode 固件（2 MiB）
  - `0x80200000 ~ bss_end`：内核镜像（`.text` / `.rodata` / `.data` / `.bss`，当前 `bss_end ≈ 0x803DC038`）
  - `0x80400000 ~ 0x805FEFFF`：内核栈区（M1 将按核切分 per-CPU 内核栈）
  - `0x805FF000 ~ 0x805FFFFF`：内核初始页目录 `kpgdir`
  - `0x80600000 ~ 0x83FFFFFF`：`pages[]` 数组与可分配物理页池
- **用户虚拟地址布局**：
  - `0x00400000`（`UTEXT`）：用户程序代码段起始
  - `0x5FC00000`（`FDTABLE`）/ `0x60000000`（`FILEBASE`）：文件描述符与映射区
  - `0x7F3FE000`（`USTACKTOP`）/ `0x7F400000`（`UTOP` / `UXSTACKTOP` / `UENVS`）
  - `0x7F800000`（`UPAGES`）/ `0x7FC00000`（`UVPT`）/ `0x80000000`（`ULIM`）
- **工具链与测试**：
  - 宿主机：`clang 21` + `ld.lld-21`（自动回退，亦兼容 `riscv64-unknown-elf-gcc`）、`qemu-system-riscv32`、`/sbin/mkfs.ext4`。
  - 每个里程碑完成后均需补充自动化 QEMU 回归测试，确保既有 Lab4/Lab5/Lab6 测试全部保持通过。
