# Extra Lab 03：纯 C ext4 文件系统

> **挖空起始分支**：`el-03`（完成 EL02 提交后执行 `git merge el-03` 合入本关脚手架，用 `grep -rn "Exercise EL3" fs` 查看全部 9 处填空）
> **标准答案分支**：`feat/el-03`（卡壳或验收后可执行 `git diff el-03..feat/el-03 -- fs` 对照本关填空标准答案）

---

## EL03.1 实验目的

1. 告别仅能在课程内自娱自乐的教学版 `fsformat` 文件系统，亲手用纯 C 从零编写一个**与宿主机 Linux `mkfs.ext4` / `e2fsck` 100% 二进制兼容的 ext4 文件系统驱动**；
2. 理解 VirtIO-blk 整块（4 KiB / 8 扇区）DMA 传输优化，以及微内核页面映射架构下 **LRU 块缓存（Buffer Cache）** 的固定（Pinning）与淘汰机制；
3. 掌握 ext4 的磁盘布局：Superblock（`0xEF53`）、块组描述符（Block Group Descriptor）、块位图与 Inode 位图、256 字节扩展 Inode；
4. 深入实现 ext4 最核心的数据结构——**Extent Tree（区间树，`0xF30A`）** 的多级查找、连续块合并、根节点深度提升（`eh_depth: 0 → 1`）、叶子节点分裂与文件截断；
5. 实现 `ext4_dir_entry_2` 变长目录项的查找、拆分插入、前驱合并删除及跨目录原子 `rename`，并用宿主机 `/sbin/e2fsck -fn target/fs.img` 完成最严苛的工业级合规校验。

在操作系统课程设计里，最让人热血沸腾的时刻之一，就是你的内核不再依赖自造的玩具打包器，而是直接挂载 `/sbin/mkfs.ext4` 生成的真实 Linux 磁盘镜像，在里面跑完大文件分裂、目录移动和删除后关机，回到宿主机敲下一行 `e2fsck -fn target/fs.img`，屏幕上干净利落地打出 `Pass 1..5` 零错误！本次实验我们就来完成这件事。

---

## EL03.2 ext4 镜像构建与磁盘布局全景

### 1. 用宿主机 `mkfs.ext4` 直接免 root 打包根文件系统

Linux 自带的 `e2fsprogs`（`/sbin/mkfs.ext4`）支持 `-d <root_dir>` 参数，无需 `sudo` 或 `mount -o loop` 即可直接把一个宿主机目录打包进 ext4 镜像。为了把精力聚焦在 ext4 核心存储结构（Extent Tree + 块组 + 变长目录）上，我们显式开启 `extent` 并关闭日志（`^has_journal`）、元数据校验和（`^metadata_csum`）与 64 位块号（`^64bit`）：

```bash
dd if=/dev/zero of=target/fs.img bs=4096 count=4096 2>/dev/null
/sbin/mkfs.ext4 -q -F -b 4096 \
    -O extent,^has_journal,^metadata_csum,^64bit \
    -d target/rootfs target/fs.img
```

对于 16 MiB（4096 个 4 KiB 块）的镜像，由于每个块组默认管理 `32768` 个块（128 MiB），整个分区恰好构成 **Block Group 0**（但我们的代码应当按通用多块组数组编写，从而轻松支持更大容量镜像）。其磁盘布局如下：

```text
Block 0 (4096 B)                 Block 1 (4096 B)          Block B_bm   Block I_bm   Block I_tbl ..        数据块 / Extent 树节点块
┌──────────┬───────────────────┐ ┌───────────────────────┐ ┌──────────┐ ┌──────────┐ ┌───────────────────┐ ┌────────────────────────┐
│ 0..1023  │ 1024..2047        │ │ ext4_group_desc[0..G] │ │  Block   │ │  Inode   │ │ 256B ext4_inode[] │ │ 目录项块 / 文件数据块 /  │
│ 引导留空 │ ext4_super_block  │ │   (每项 32 Bytes)     │ │  Bitmap  │ │  Bitmap  │ │ (ino 从 1 开始计) │ │ 外部 Extent 叶子/索引块 │
│          │ (magic = 0xEF53)  │ │                       │ │          │ │          │ │ Root 目录 ino = 2 │ │ (magic = 0xF30A)       │
└──────────┴───────────────────┘ └───────────────────────┘ └──────────┘ └──────────┘ └───────────────────┘ └────────────────────────┘
```

在 `el-03` 分支中，`fs/Makefile` 已切换为上述 `/sbin/mkfs.ext4 -d` 构建流程（生成后可随时用 `/sbin/dumpe2fs -h target/fs.img` 观察实际的块组参数）。

---

## EL03.3 4KB 整块 DMA 与微内核 LRU 块缓存

### 1. 升级 `fs/ide.c`：从单扇区到 4KB 整块 DMA

原版 `fs/ide.c` 中的 `disk.buffer` 只有 `512` 字节（1 个扇区），每次读写一个 4 KiB 文件系统块都要发起 **8 次** VirtIO 环形队列请求与 MMIO 通知。

只要把 `disk.buffer` 扩大为**按页对齐的 4096 字节**：
```c
char buffer[BY2PG] __attribute__((aligned(BY2PG)));
```
因为页对齐保证了这 4096 字节一定落在**同一个连续物理页**内，不会跨越物理页边界，所以 `get_pa((u_int)disk.buffer)` 对整个 4 KiB 区间完全有效！在 `ide_read` / `ide_write` 中当剩余扇区数 `nsecs >= SECT2BLK`（8）时，单次 VirtIO 请求直接传输 `8 * 512 = 4096` 字节，磁盘吞吐立即提升近 8 倍。

### 2. 设计 `fs/bcache.c`：小心微内核共享映射页被淘汰！

原版 MOS 用 `DISKMAP + blockno * 4096` 把整块磁盘静态映射到虚拟内存，既浪费地址空间又缺乏容量控制。我们将其替换为定容 **LRU 块缓存**（例如 `BCACHE_NBUF = 512` 个 4 KiB 缓冲槽 = 2 MiB，映射在 `0x20000000` 起始处，按需调用 `syscall_mem_alloc(..., PTE_U | PTE_R | PTE_W | PTE_D | PTE_LIBRARY)` 分配物理页）。

**微内核下的关键陷阱**：
当客户端调用 `open()` 打开文件时，`fs_serv` 会通过 `serve_map` 把块缓存槽里的 `b->data` 页面（带 `PTE_LIBRARY`）直接共享映射进客户端的 `FILEBASE` 地址空间，之后 `fs_serv` 自己就已经调了 `brelse(b)`（`b->refcnt == 0`）。如果此时缓存满了，LRU 把这个槽位淘汰并读入另一个磁盘块，**客户端手里映射的同一张物理页内容就会瞬间变成别的磁盘块数据**！

如何优雅地彻底杜绝这个问题？利用 GMOS 现成的 `pageref(b->data)`！
- 当只有 `fs_serv` 自己映射了该缓冲页时，`pageref(b->data) == 1`；
- 只要世界上还有**任何一个客户端进程**映射着这张文件页，`pageref(b->data)` 就一定 **`> 1`**！
- 因此，LRU 淘汰条件只需同时满足：**`b->refcnt == 0 && pageref(b->data) <= 1`**（若被淘汰块 `b->dirty == 1`，先写回磁盘再复用）。

> **Exercise EL3.1** 实现 4 KiB 批量 VirtIO-blk 读取与防共享页误淘汰的 LRU 选择（`fs/ide.c` & `fs/bcache.c`，共 2 空）
> 1. **`(1/2)` `ide_read`（`fs/ide.c`）**：参照下方的 `ide_write`，利用页对齐的 4 KiB `disk.buffer` 按单次最多 `SECT2BLK`（8 扇区）调用 `virtio_blk_xfer(VIRTIO_BLK_T_IN, secno, chunk)` 批量读入数据；
> 2. **`(2/2)` `bread`（`fs/bcache.c`）**：当块缓存槽全满（`victim < 0`）时，扫描挑选 `lru_tick` 最小且**既未被 `fs_serv` 持有（`refcnt == 0`）、也未被任何客户端通过 `FSREQ_MAP` 共享映射（`pageref(data) <= 1`）**的缓冲槽作为淘汰目标。

> **Thinking EL3.1**
> 如果某个客户端以可写方式（`O_RDWR` 或 `O_WRONLY`）打开文件并通过 `FSREQ_MAP` 拿到 `PTE_LIBRARY` 共享页，直接修改了内存后**没有调用 `close(fd)` 就直接 `exit()` 退出了**（故未发送 `FSREQ_DIRTY`），怎样保证它的修改不会在后续淘汰或 `sync()` 时丢失？提示：思考在 `serve_map` 分发可写映射的瞬间做标记。

---

## EL03.4 Superblock、块组描述符与 `e2fsck` 六大合规不变式

要让宿主机 `/sbin/e2fsck -fn` 的 5 个检查阶段（Pass 1~5）零警告通过，编写 `fs/ext4.h` 和 `fs/ext4.c` 时必须严格遵守以下 **6 条 ext4 元数据不变式**：

1. **Inode 编号从 `1` 起算，且严禁分配保留 Inode**：
   - `ino` 的块组号为 `g = (ino - 1) / s_inodes_per_group`，组内下标为 `local = (ino - 1) % s_inodes_per_group`；
   - 根目录固定为 `EXT4_ROOT_INO = 2`；分配新 Inode 时必须跳过 `< sb.s_first_ino`（通常为 `11`）的保留号。
2. **256 字节 Inode 的 `i_extra_isize` 字段（Pass 1 必查）**：
   - 现代 `mkfs.ext4` 默认开启 `extra_isize` 特性（`s_inode_size = 256`，经典 ext2 Inode 占前 128 字节）。新建任何 Inode 时，除了清零 256 字节外，**必须在偏移 `0x80`（128）处填入 `node.i_extra_isize = sb.s_want_extra_isize ? sb.s_want_extra_isize : 32`**！
3. **`i_blocks_lo` 的单位是 512B 扇区，且包含外部 Extent 元数据块（Pass 1 必查）**：
   - 每给该 Inode 分配一个 4 KiB 块（**无论是文件/目录的数据块，还是 Extent Tree 分裂分配的外部叶子/索引块**），`node.i_blocks_lo` 都必须 **`+= 8`**（`BY2BLK / 512`）；释放时对应 **`-= 8`**！
4. **空闲块数与空闲 Inode 数的双处同步（Pass 5 必查）**：
   - 分配或释放块/Inode 时，不仅要翻转位图对应 bit，还必须同步增减块组描述符 `gds[g].bg_free_blocks_count_lo`（或 `bg_free_inodes_count_lo`）**以及**超级块 `sb.s_free_blocks_count_lo`（或 `sb.s_free_inodes_count`）。
5. **目录计数 `bg_used_dirs_count_lo` 与父目录 `i_links_count`（Pass 4 & Pass 5 必查）**：
   - 每新建一个目录 Inode：自身 `i_links_count = 2`（来自父目录项和自身的 `.`），父目录 `i_links_count++`（来自子目录的 `..`），所在块组 `gds[g].bg_used_dirs_count_lo++`；
   - 每删除一个空目录：父目录 `i_links_count--`，所在块组 `gds[g].bg_used_dirs_count_lo--`。
6. **已释放 Inode 的 `dtime` 检查（Pass 1 必查）**：
   - 当 Inode 位图某位为 `0`（空闲），但磁盘上对应 Inode 槽的 `i_mode != 0 && i_dtime == 0` 时，`e2fsck` 会报错 `Deleted inode X has zero dtime`。最干净的做法是在 `ext4_free_inode()` 中直接将该 256B Inode 槽全部清零写回（`i_mode = 0`）。

> **Exercise EL3.2** 实现 ext4 物理块分配与 256B Inode 分配（`fs/ext4.c`，共 2 空）
> 1. **`(1/2)` `ext4_alloc_block`**：扫描有空闲块的块组位图（`bno >= 2`），置位后**同步扣减** `gds[g].bg_free_blocks_count_lo` 与 `sb.s_free_blocks_count_lo`（调用 `write_gd` / `write_super`），并将新分配的 4 KiB 数据块清零；
> 2. **`(2/2)` `ext4_alloc_inode`**：跳过 `< first_ino` 的保留 Inode 扫描位图，同步更新空闲 Inode 数（若 `is_dir` 则递增 `gds[g].bg_used_dirs_count_lo`），清零初始化 256B `ext4_inode`，设置 `i_mode`、`i_links_count`（目录为 `2`，文件为 `1`）、**`i_extra_isize = 32`** 与 `init_extent_root(&node)` 后写回磁盘。

---

## EL03.5 ext4 的灵魂：Extent Tree（区间树）

传统 ext2/ext3 用 12 个直接块指针 + 一/二/三级间接块映射文件，大文件既浪费元数据块又慢。ext4 在 Inode 的 60 字节 `i_block[15]` 空间里直接嵌入了一棵 B+ 树风格的 **Extent Tree**（设置 `i_flags |= EXT4_EXTENTS_FL`）：

- 每个节点开头都是 12 字节的 `ext4_extent_header`（`eh_magic = 0xF30A`）：
  - 当 `eh_depth == 0` 时，后面紧跟 `eh_entries` 个 12 字节的叶子区间 `ext4_extent { ee_block, ee_len, ee_start_hi, ee_start_lo }`，**一条记录就能表达多达 32768 个连续的 4KB 块（128 MiB）**！Inode 内部 60 字节可放 `1` 个头 + `4` 条 extent；
  - 当碎片较多、4 条 extent 放不下时，根节点提升为 **`eh_depth == 1`**，后面存放最多 `4` 条索引项 `ext4_extent_idx { ei_block, ei_leaf_lo, ... }`，每条指向一个独立的 4 KiB 外部叶子块；每个 4 KiB 外部叶子块可容纳 `(4096 - 12) / 12 = 340` 条 extent（单层索引即可表达 $4 \times 340 = 1360$ 段不连续区间）！

```text
[分裂前: eh_depth = 0 (Inode 内联 4 条满)]
Inode.i_block (60B): [hdr: depth=0, entries=4, max=4] [ext0] [ext1] [ext2] [ext3]
                               │
                 插入第 5 段不连续区间 ext4 ──► 分配外部块 leaf_bno (i_blocks_lo += 8)
                               ▼
[分裂后: eh_depth = 1]
Inode.i_block (60B): [hdr: depth=1, entries=1, max=4] [idx0: ei_block=ext0.ee_block, leaf=leaf_bno] [ ] [ ] [ ]
                                                                     │
                                                                     ▼
Block leaf_bno (4KB): [hdr: depth=0, entries=5, max=340] [ext0] [ext1] [ext2] [ext3] [ext4] ... (剩余 335 槽空闲)
```

实现 Extent Tree 时抓住四个要点：
1. **查找路径（支持任意 `eh_depth >= 0`）**：循环当 `eh_depth > 0` 时，在 `ext4_extent_idx` 数组中找到满足 `idx[k].ei_block <= lblock` 的最大下标 `k`，读出 `idx[k].ei_leaf_lo` 继续下潜，直到 `eh_depth == 0` 的叶子节点匹配 `lblock ∈ [ee_block, ee_block + len)`；
2. **连续块自动合并**：插入单块 `(lblock, pblock)` 时，先找按 `ee_block` 升序的插入位置 `pos`；若与左邻 `ext[pos - 1]` 满足逻辑块号与物理块号同时连续（`ee_block + ee_len == lblock && ee_start_lo + ee_len == pblock`），直接 `ee_len++` 原地合并！
3. **索引首块同步不变式（`e2fsck` 必查）**：在 `eh_depth == 1` 下，每当修改或分裂第 `k` 个外部叶子块后，**必须确保父节点 `ridx[k].ei_block == leaf_ext[0].ee_block`**！
4. **逆序截断（`ext4_truncate_inode`）**：计算保留块数 `keep_blocks = ceil(newsize / 4096)`，从后往前扫描叶子中的 extent：完全超出 `keep_blocks` 的整段释放并移除条目；横跨边界的释放尾部物理块并缩短 `ee_len`；若某个外部叶子块变空（`eh_entries == 0`），连同该外部叶子块一并释放（`freed_blks++`），全部变空时把根节点退回 `eh_depth = 0`；最后若 `newsize` 不是 4096 整数倍，记得把最后一个保留块的 `[newsize % 4096, 4096)` 尾部字节清零。

> **Note EL3.1**
> 注意空文件边界：若某个 0 字节文件的 `i_block` 全为 `0`（尚未写入 `0xF30A` 头），首次访问时若 `i_size_lo == 0 && i_blocks_lo == 0`，应自动为其初始化空的 `eh_magic = 0xF30A, eh_max = 4, eh_depth = 0` 头。另外 `ee_len > 0x8000` 在 ext4 规范中代表预分配未初始化区间（真实长度为 `ee_len - 0x8000`），写入时需先清零并去掉 `0x8000` 标志位。

> **Exercise EL3.3** 实现 Extent 连续块合并与 `eh_depth: 0 → 1` 根节点分裂提升（`fs/ext4.c`，共 2 空）
> 1. **`(1/2)` `leaf_try_insert`**：在 `eh_depth == 0` 的叶子节点中定位按 `ee_block` 升序的插入下标 `pos`；若与左邻或右邻 Extent 在逻辑块号与物理块号上同时连续且未满 32768 块则原地合并扩展 `ee_len`，否则在未超出 `eh_max` 时右移腾出 `ext[pos]` 插入新区间；
> 2. **`(2/2)` `ext4_map_block` 根提升分支**：当 Inode 内联 4 条 Extent 已满时，调用 `ext4_alloc_block(&leaf_bno)` 分配外部 4 KiB 叶子块（**记得 `inode->i_blocks_lo += SECT2BLK`！**），将原 4 条内联 Extent 拷入外部块（`eh_max = EXT_LEAF_MAX`）并调用 `leaf_try_insert` 插入新块，最后把 `inode->i_block` 改写为 `eh_depth = 1, eh_entries = 1` 的索引根指向 `leaf_bno`。

---

## EL03.6 变长目录项、跨目录 `rename` 与 `fs_serv` 桥接

### 1. `ext4_dir_entry_2` 的 `rec_len` 拆分与合并

ext4 目录的数据块由一串紧凑排列的变长记录组成，**每条记录绝不跨 4 KiB 块边界，且每个 4 KiB 块内所有记录的 `rec_len` 之和恒等于 `4096`**：

```text
┌──────────┬─────────┬──────────┬───────────┬──────────────────┬─────────┐
│ inode(4) │rec_len(2)│name_len(1)│file_type(1)│ name[name_len]   │ 4B 对齐填充 / 尾部空闲空间 │
└──────────┴─────────┴──────────┴───────────┴──────────────────┴─────────┘
  实际占用最小长度: EXT4_DIR_REC_LEN(name_len) = ((8 + name_len + 3) & ~3)
```

- **新建目录（`ext4_create(..., is_dir=1)`）**：分配首块，写入两条记录：偏移 `0` 的 `"."`（`rec_len = 12, file_type = EXT4_FT_DIR`）和偏移 `12` 的 `".."`（`rec_len = 4096 - 12 = 4084, file_type = EXT4_FT_DIR`）；
- **插入目录项（`ext4_dir_add`）**：扫描现有目录块，若遇到 `inode == 0 && rec_len >= need` 直接复用；若遇到有效项但带有富余尾部（`rec_len >= used + need`），将前项缩为 `used`，在 `off + used` 处切出 `rec_len - used` 的新项；若所有块都塞不下，为目录追加一个新 4 KiB 块（`dir.i_size_lo += 4096`），首项 `rec_len = 4096`；
- **删除目录项（`ext4_dir_remove_entry`）**：若不是块内首项，直接把被删项的 `rec_len` 累加到前驱项 `prev->rec_len += de->rec_len`；若是块内首项（`off == 0`），将 `de->inode = 0` 即可。
- **HTree 标志清理**：如果被修改的目录原本带有 `mkfs.ext4` 生成的 `EXT4_INDEX_FL`（`0x1000`），线性修改目录项时记得清除 `dir.i_flags &= ~EXT4_INDEX_FL`，`e2fsck` 就会按标准线性目录校验，完全合法。

### 2. 原生跨目录 `ext4_rename(oldpath, newpath)`

有了目录项操作，实现真正的 POSIX 级原子 `rename` 非常直观：
1. 若源是目录，先沿着目标父目录向上查 `".."` 直到根，**禁止把目录移动到它自己或它的子孙目录里**（否则会形成断开根目录的孤儿环，`e2fsck` Pass 3 会立即揪出！）；
2. 若目标已存在：校验类型一致（目录只能覆盖空目录，文件覆盖文件），先 `unlink` 旧目标；
3. 在新父目录 `ext4_dir_add` 指向 `src_ino`，再从旧父目录 `ext4_dir_remove_entry`（不释放 `src_ino`！）；
4. **若移动的是目录且跨了不同父目录**：把该目录首块里的 `".."` 条目的 `inode` 改写为 `new_dir_ino`，并将 `old_dir.i_links_count--`、`new_dir.i_links_count++`！

### 3. `fs/serv.c` 目录快照桥接：让上层工具零修改运行！

在 EL02 中，`ls`、`rm -r` 和 `sh` 的 Tab 补全都是通过 `open(dir, O_RDONLY)` 后循环读取 256 字节的 `struct File` 来遍历目录的。怎样不改任何上层应用就能直接遍历 ext4 目录？

在 `fs/serv.c` 的 `serve_open` 中：当打开的目标 Inode 是目录时，调用 `ext4_dir_iterate` 遍历其目录项（跳过 `"."` 与 `".."`），在 `DIRSNAP_BASE_VA`（`0x30000000`）按需分配快照页，为每个子项合成一条 `struct File`（填入 `f_name`、子 Inode 的 `f_size` 与 `FTYPE_DIR / FTYPE_REG`），并把 `ff->f_file.f_size` 设为 `子项数 * sizeof(struct File)`！客户端随后发来的 `FSREQ_MAP` 直接映射这些快照页即可。

> **Note EL3.2**
> 翻看 `user/ls.c` 会发现，`lsdir()` 读完目录后并没有显式调用 `close(fd)` 就退出了进程！因此 `fs/serv.c` 除了在 `serve_close` 里释放目录快照页外，在 `open_alloc()` 发现某个 `opentab[i]` 的 `pageref(o_ff) == 1`（原客户端已退出）并准备复用该槽位时，也必须顺手调用 `open_free_dirsnap(&opentab[i])` 回收旧快照页，防止内存泄漏。

> **Exercise EL3.4** 实现变长目录项 `rec_len` 拆分插入与跨目录 `rename` 链接数维护（`fs/ext4.c`，共 2 空）
> 1. **`(1/2)` `ext4_dir_add`**：扫描现有目录块中的 `ext4_dir_entry_2`，若遇到 `inode == 0 && rec_len >= need` 则原地复用；若有效项的 `rec_len >= used + need`（其中 `used = EXT4_DIR_REC_LEN(de->name_len)`），将前项 `rec_len` 收缩为 `used`，并在 `off + used` 处切分出长度为 `old_rec_len - used` 的新目录项；
> 2. **`(2/2)` `ext4_rename`**：当跨不同父目录移动子目录（`src_is_dir && old_dir != new_dir`）时，调用 `ext4_dir_set_dotdot(src_ino, new_dir)` 更新其 `".."` 指向，并将旧父目录 `i_links_count--`、新父目录 `i_links_count++` 写回磁盘，确保 `e2fsck` Pass 4 引用计数完全一致。

> **Exercise EL3.5** 实现微内核 `FSREQ_MAP` 目录快照与块缓存桥接（`fs/serv.c`，共 1 空）
> 在 `fs/serv.c` 中补全 `serve_map()`：若打开句柄为目录（`pOpen->o_isdir`），校验页号并通过 `ipc_send` 共享映射合成目录快照页 `DIRSNAP_VA(slot, filebno)`；若为普通文件，读取 Inode 校验块号范围，调用 `ext4_map_block(..., create=1, &pblk)` 与 `bread(pblk)` 获取块缓存页（若非只读打开则提前标记 `bdirty(b)`），`brelse(b)` 后将 `b->data` 以 `PTE_LIBRARY` 映射给客户端（完成后运行 `testext4` 与宿主机 `/sbin/e2fsck -fn target/fs.img` 验收！）。

> **Thinking EL3.2**
> 为什么我们构造 `testext4` 的树分裂测试时，要用两个文件 `A` 和 `B` **交替各写 1 个 4KB 块**，而不是直接往单个文件连续写 80 KB？如果往单个文件连续写 80 KB（20 个块），它在 ext4 Inode 里实际会占用几条 `ext4_extent`？

---

## EL03.7 实验正确结果

1. 编译打包并先检查初始镜像：
   ```bash
   make clean && make all
   /sbin/e2fsck -fn target/fs.img
   ```
2. 启动 4 核 QEMU 运行 `ls` 与 `testext4` 后正常 `halt` 关机：
   ```text
   FS (ext4) is running
   Init virtIO block device (4KB block DMA)...
   [ext4] mounted: 4096 blocks (2464 free), 4096 inodes (4056 free), 1 group(s)
   ...
   gmos:/$ ls
   lost+found cat.b cp.b echo.b free.b grep.b halt.b head.b init.b ls.b ... testext4.b ...

   gmos:/$ testext4
   testext4: [1/4] testing 80 KiB large file write/read...
   testext4: [2/4] testing interleaved multi-extent split (eh_depth 0 -> 1) & truncate...
   testext4: [3/4] testing nested mkdir, 24-file directory & cross-dir rename...
   testext4: [4/4] writing persistent verification file & syncing...
   testext4 passed!

   gmos:/$ halt
   ```
3. **关键验收**：在宿主机对刚刚被 GMOS 大量写入、分裂、截断和跨目录移动过的 `target/fs.img` 执行 `e2fsck`：
   ```bash
   $ /sbin/e2fsck -fn target/fs.img
   e2fsck 1.47.0 (5-Feb-2023)
   Pass 1: Checking inodes, blocks, and sizes
   Pass 2: Checking directory structure
   Pass 3: Checking directory connectivity
   Pass 4: Checking reference counts
   Pass 5: Checking group summary information
   target/fs.img: 57/4096 files (3.5% non-contiguous), 1653/4096 blocks
   ```
   退出码为 `0`！再次执行 `make run`（不重新 `make image`），`cat /ext4_persist.txt` 与 `ls -l /ext4_moved_sub` 数据完好无损；执行 `rm -r /ext4_moved_sub /ext4_persist.txt` 后关机再跑一次 `e2fsck -fn target/fs.img`，文件数与已用块数将**分毫不差地回到初始的 `40/4096 files, 1632/4096 blocks`**（零块泄漏、零 Inode 泄漏）！

---

## EL03.8 任务列表

- [ ] **Exercise EL3.1**（`fs/ide.c` & `fs/bcache.c`，`1/2`~`2/2`）：补全 4 KiB 批量 VirtIO-blk 读取与感知 `pageref` 的 LRU 块淘汰
- [ ] **Exercise EL3.2**（`fs/ext4.c`，`1/2`~`2/2`）：实现 `ext4_alloc_block` 与 256B `ext4_alloc_inode`（含 `i_extra_isize` 与块组统计同步）
- [ ] **Exercise EL3.3**（`fs/ext4.c`，`1/2`~`2/2`）：实现 Extent 连续区间合并 `leaf_try_insert` 与 `eh_depth: 0 → 1` 根节点提升
- [ ] **Exercise EL3.4**（`fs/ext4.c`，`1/2`~`2/2`）：实现变长目录项 `rec_len` 拆分插入与跨目录 `rename` 父目录链接计数维护
- [ ] **Exercise EL3.5**（`fs/serv.c`）：实现 `serve_map` 桥接，通过双次启动 `testext4` 与宿主机 `/sbin/e2fsck -fn target/fs.img` 零错误校验

## EL03.9 实验思考

- **Thinking EL3.1**：微内核 `PTE_LIBRARY` 页面映射下客户端未 `close` 即退出时的脏页落盘保障
- **Thinking EL3.2**：Extent 连续区间合并特性对单文件顺序写 vs 多文件交错写的元数据开销影响
