# GMOS

Grub's MOS transplanted from MIPS (BUAA MOS) to **RISC-V 32 (`rv32im_zicsr`, Sv32)**, running on QEMU `virt` with OpenSBI and VirtIO-blk.

- **Extra Lab 实验指导书（EL01 ~ EL05）**：[docs/guide/README.md](docs/guide/README.md)（完全复刻北航 MOS 课程实验体例：`el-01` ~ `el-05` 为**挖空填空起始分支**，支持建分支后一路 `git merge el-02..05` 零冲突增量闯关；`feat/el-01` ~ `feat/el-05` 为**完整标准答案分支**；`master` 保持纯净 Lab6 代码基线）
- **演进路线与架构设计文档**：[docs/ROADMAP.md](docs/ROADMAP.md)（SMP 多核 / 现代 Shell / ext4 / 极简 RV32 `cc` / 微内核网络栈）

## 已完成功能

- **Lab 1**：内核启动、OpenSBI 串口输出与 `printk`
- **Lab 2**：物理内存管理与 Sv32 二级页表虚拟内存
- **Lab 3**：进程管理（`Env`）、OpenSBI 时钟中断与时间片轮转调度
- **Lab 4**：系统调用、进程间通信（IPC）与用户态写时复制（COW `fork`）
- **Lab 5**：用户态 VirtIO-blk v2 块设备驱动与微内核文件系统服务（`fs_serv`）
- **Lab 6**：管道（`pipe`）、进程加载（`spawn` / `wait`）、`icode` → `init` → 交互式 Shell（`sh`，支持 `<` / `>` 重定向、`|` 管道、`;` / `&`）及常用工具（`ls` / `cat` / `echo` / `num` / `halt`）

## 构建与运行环境

### 依赖

- **宿主机 C 编译器 & 构建工具**：`gcc` / `cc`、`make`
- **RISC-V 交叉工具链**（二选一，`include.mk` 会自动检测）：
  1. **GCC**：`riscv64-unknown-elf-gcc` + `riscv64-unknown-elf-ld`（已安装时优先使用）
  2. **Clang + LLD**：`clang` + `ld.lld`（或 `ld.lld-21` 等版本后缀），无 `riscv64-unknown-elf-gcc` 时自动切换
- **模拟器**：`qemu-system-riscv32`
- **RV32 SBI 固件**：
  - 如果系统已自带 `/usr/share/qemu/opensbi-riscv32-generic-fw_dynamic.bin`，`make run` 会直接使用 QEMU 默认的 OpenSBI。
  - 如果系统 QEMU 仅打包了 64 位 OpenSBI（如 Debian 默认环境），`Makefile` 会自动编译仓库内置的最小 M-mode SBI 固件（`sbi/sbi.S` -> `target/sbi.elf`），并通过 `-bios target/sbi.elf` 引导启动。

当前已验证环境：
- `Debian clang 21.1.8` + `ld.lld-21`
- `QEMU 7.2.22`（`qemu-system-riscv32 -machine virt -m 64M`）+ 内置 `sbi/sbi.S`

### 编译与启动

```bash
# 编译内核（target/mos）与磁盘镜像（target/fs.img，包含全部 Lab6 用户程序）
make all

# 启动 QEMU 进入交互式 GMOS Shell（icode -> init -> sh）
make run

# 启动 QEMU 并挂起等待 GDB 连接（端口 1234）
make rdbg

# 清理构建产物
make clean
```

进入 Shell 后可以直接体验命令与内置测试：

```text
$ ls
$ cat motd | num
$ echo hello gmos > hello.txt
$ cat hello.txt
$ testpipe
$ testpiperace
$ testptelibrary
$ testbss
$ testfdsharing
$ halt
```

如需手动指定工具链：

```bash
make all TOOLCHAIN=clang
# 或
make all TOOLCHAIN=gcc
```

> **提示**：切换默认启动的用户程序（如 `user_icode`、`user_fstest`、`user_pingpong`）可直接修改 `init/init.c` 中的 `ENV_CREATE(...)` 后重新 `make all && make run`。
