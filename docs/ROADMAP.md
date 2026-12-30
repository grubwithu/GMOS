# GMOS Extra Lab 开发路线图（EL01 ~ EL05）

本文档记录 GMOS 在完成 BUAA MOS Lab1~Lab6（RISC-V 32 / Sv32 / QEMU virt）后的 5 个 Extra Lab 演进计划。

- **分支约定**：
  - `master`：保留纯净 Lab6 基线代码与全部文档/实验指导书（`docs/guide/`）；
  - `el-01` ~ `el-05`：**挖空填空实验起始分支链**（复刻北航 MOS 增量 `git merge` 模式：每个分支提供该实验的头文件/脚手架/测试程序，并将核心机制挖空标记为 `Exercise ELx.y`）；
  - `feat/el-01` ~ `feat/el-05`：存放各 Extra Lab 的**完整可运行标准答案**。

## 总体进度

| 编号 | 任务 | 挖空起始分支 | 标准答案分支 | 架构设计 | 实验指导书 | 状态 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **EL01** | 多核调度支持（SMP） | `el-01` | `feat/el-01` | [01-smp.md](01-smp.md) | [guide/el01-smp.md](guide/el01-smp.md) | ✅ 已完成 |
| **EL02** | 更现代化的 Shell 与用户态基础设施 | `el-02` | `feat/el-02` | [02-shell.md](02-shell.md) | [guide/el02-shell.md](guide/el02-shell.md) | ✅ 已完成 |
| **EL03** | 纯 C ext4 文件系统 | `el-03` | `feat/el-03` | [03-ext4.md](03-ext4.md) | [guide/el03-ext4.md](guide/el03-ext4.md) | ✅ 已完成 |
| **EL04** | 极简教学级 RV32 `cc` 编译器 | `el-04` | `feat/el-04` | [04-cc.md](04-cc.md) | [guide/el04-cc.md](guide/el04-cc.md) | ✅ 已完成 |
| **EL05** | 微内核最小网络栈（VirtIO-Net + TCP/IP） | `el-05` | `feat/el-05` | [05-net.md](05-net.md) | [guide/el05-net.md](guide/el05-net.md) | ✅ 已完成 |

---

## 阶段依赖关系

```text
EL01: SMP 多核调度 (feat/el-01)
  └─► 提供稳定的多核并发执行底座（自旋锁、每核栈/idle、env_cpu）
        │
        ▼
EL02: 现代 Shell + 用户态基础设施 (feat/el-02)
  └─► 补齐 malloc/free、进程退出码（exit/waitpid）、CWD、ANSI 行编辑与常用工具
        │
        ▼
EL03: 纯 C ext4 文件系统 (feat/el-03)
  └─► 替换原有 MOS 简易文件系统，直接挂载宿主机 mkfs.ext4 生成的标准镜像
        │
        ▼
EL04: 极简 RV32 cc 编译器 (feat/el-04)
  └─► 依托 ext4 持久化源码/产物 + 现代 Shell 编辑执行 + malloc 动态堆，宿内编译运行 C 程序
        │
        ▼
EL05: 微内核最小网络栈 (feat/el-05)
  └─► VirtIO-Net v2 + PLIC 中断唤醒 + Eth/ARP/IP/ICMP/UDP/TCP + devsock Socket
```

---

## 当前系统关键约束（Lab6 `master` 基线）

- **架构与 ABI**：`rv32im_zicsr`（EL01 起升级为 `rv32ima_zicsr`）、`ilp32`、Sv32 二级页表。
- **物理内存布局（64 MiB）**：
  - `0x80000000 ~ 0x801FFFFF`：OpenSBI / 内置 `sbi/sbi.S` M-mode 固件（2 MiB）
  - `0x80200000 ~ bss_end`：内核镜像（`.text` / `.rodata` / `.data` / `.bss`）
  - `0x805FF000 ~ 0x805FFFFF`：内核初始页目录 `kpgdir`
  - `0x80600000 ~ 0x83FFFFFF`：`pages[]` 数组与可分配物理页池
- **用户虚拟地址布局**：
  - `0x00400000`（`UTEXT`）：用户程序代码段起始
  - `0x5FC00000`（`FDTABLE`）/ `0x60000000`（`FILEBASE`）：文件描述符与映射区
  - `0x7F3FE000`（`USTACKTOP`）/ `0x7F400000`（`UTOP` / `UXSTACKTOP` / `UENVS`）
  - `0x7F800000`（`UPAGES`）/ `0x7FC00000`（`UVPT`）/ `0x80000000`（`ULIM`）
- **工具链与测试**：
  - 宿主机：`clang 21` + `ld.lld-21`（自动回退，亦兼容 `riscv64-unknown-elf-gcc`）、`qemu-system-riscv32`、`/sbin/mkfs.ext4`。
