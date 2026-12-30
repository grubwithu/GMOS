# Extra Lab 02：更现代化的 Shell 与用户态基础设施

> **挖空起始分支**：`el-02`（完成 EL01 提交后执行 `git merge el-02` 合入本关脚手架，用 `grep -rn "Exercise EL2" kern user` 查看全部 10 处填空）
> **标准答案分支**：`feat/el-02`（卡壳或验收后可执行 `git diff el-02..feat/el-02 -- kern user` 对照本关填空标准答案）

---

## EL02.1 实验目的

1. 为用户态运行时补齐现代 C 程序依赖的三项核心基础设施：**动态堆内存分配器（`malloc / free / calloc / realloc`）**、**进程退出码（`exit_code` / `waitpid`）** 与 **当前工作目录（CWD 与相对路径规范化）**；
2. 理解终端原始模式（Raw Mode）与标准模式（Cooked / Echo Mode）的区别，基于 ANSI / VT100 转义序列实现带行内光标编辑、命令历史回溯与 `Tab` 自动补全的 `readline` 行编辑器；
3. 扩展 Lab6 教学版 Shell 的词法与语法执行器，支持 `&&` / `||` 短路逻辑、`>>` 追加重定向、环境变量（`export` / `unset` / `$VAR` / `$?` / `$$`）、引号规则与常用内置命令；
4. 构建一套贴近日常 Unix 体验的核心用户态工具集（`ps`、`free`、`mkdir`、`rm`、`touch`、`cp`、`mv`、`head`、`wc`、`grep`），为后续 EL03（ext4）和 EL04（`cc` 编译器）铺平道路。

在完成 Lab6 和 EL01 之后，GMOS 已经能在多核上跑起 `sh.b` 了。但如果你实际在终端里敲几条命令，很快就会体会到“教学原型”与“能顺手干活的系统”之间的差距：敲错一个字母没法按左方向键回去改、想重跑上一条命令没法按上方向键、没有 `cd` / `pwd` 每次都得写根目录路径、没有退出码所以写不了 `cmd1 && cmd2`、用户态连 `malloc` 都没有……本次 Extra Lab 就来亲手把这些短板一次性补齐。

---

## EL02.2 磁盘扩容与内核侧小扩展

### 1. 磁盘镜像扩容与嵌套目录刷盘

随着我们加入十几个新的用户态工具（每个带调试符号的 `.b` ELF 约数百 KiB），原来 Lab5/Lab6 默认的 4 MiB（`NBLOCK = 1024`）磁盘镜像很快就会捉襟见肘。我们可以先把磁盘镜像扩容到 **16 MiB（`NBLOCK = 4096`）**。

同时，原版 Lab5 的 `fs_sync()` 只遍历了根目录 `super->s_root` 的直接块，一旦我们在子目录（如 `/work/sub/a.txt`）下创建嵌套文件，调用 `dir_flush` 时如果不递归刷写子目录块，子目录里的文件元数据可能无法完整落盘。

在 `el-02` 分支中，`tools/fsformat.c` / `fs/Makefile` 的 16 MiB 扩容与 `fs/fs.c` 的递归子目录刷盘 `dir_flush()` 已作为脚手架配置妥当，你可以直接聚焦于进程退出码、工作目录、动态堆分配器、行编辑器与现代 Shell 执行引擎的实现。

### 2. 进程退出码与当前工作目录（CWD）

要支持 Shell 中的 `$?`、`&&`、`||` 以及 `cd` / `pwd`，内核中的进程控制块 `struct Env`（`include/env.h`）需要新增两项状态：

```c
struct Env {
    ...
    int env_cpu;              // EL01: 当前运行核号 (-1 表示未在核上运行)
    int env_exit_code;        // EL02: 进程退出码
    char env_cwd[256];        // EL02: 当前工作目录（规范化绝对路径，默认 "/"）
};
```

这里有一个非常值得思考的设计细节：**当子进程退出并调用 `env_free()` 释放 `Env` 槽位后，如果父进程还没来得及调 `waitpid()`，另一个核心上刚 `fork` 出来的新进程瞬间复用了同一个 `Env` 槽位，父进程岂不是读不到退出码了？**

一个轻量且完全不破坏原有 MOS `wait(envid)` 语义（轮询 `e->env_status == ENV_FREE`）的办法是：在 `kern/env.c` 中维护一个受 `sched_lock` 保护的 **64 项退出码环形缓存 `exit_hist[]`**，记录最近退出的 `(env_id, exit_code)`：

```text
子进程调用 exit_code(status) / return status
  └─► sys_env_exit(status)
        ├─ 记录 e->env_exit_code = status，写入 exit_hist[slot] = {e->env_id, status}
        └─ 调用 env_destroy(e) 释放进程

父进程调用 waitpid(envid, &status)
  ├─ 等待 envs[ENVX(envid)] 退出（env_status == ENV_FREE 或 env_id != envid）
  └─ 调用 sys_get_exit_code(envid) 从 exit_hist（或槽位残留记录）精确查回该 envid 的 status
```

而对于当前工作目录 `env_cwd`：
- 根进程在 `env_alloc`（`parent_id == 0`）时初始化 `e->env_cwd` 为 `"/"`；
- `fork` / `spawn` 创建子进程时，在 `env_alloc`（或 `syscall_exofork`）中自动从父进程拷贝 `env_cwd`，天然满足 Unix “子进程继承父进程工作目录、子进程 `cd` 不影响父进程”的隔离语义；
- 因为 `envs[]` 以只读方式映射在用户态 `UENVS`（`0x7F400000`），用户进程读取自己的工作目录只需直接读 `env->env_cwd`（**零系统调用开销**！），修改工作目录则通过新增的 `SYS_chdir(const char *path)` 系统调用更新 `curenv->env_cwd`。

> **Note EL2.1**
> 注意 `kern/syscall_all.c` 中 `sys_print_cons(const void *s, u_int num)` 会校验缓冲区地址 `< UTOP`（`0x7F400000`）。由于 `UENVS` 恰好位于 `UTOP` 之上，在用户态编写 `ps` 等工具打印 `envs[i].env_cwd` 时，应先将其拷贝到用户栈上的局部数组再传给 `printf`，否则直接传入 `&envs[i].env_cwd` 会被 `sys_print_cons` 判定为越界返回 `-E_INVAL`！

> **Exercise EL2.1** 实现进程退出码、工作目录系统调用与 `waitpid`（`kern/syscall_all.c` & `user/lib/wait.c`，共 3 空）
> 1. **`(1/3)` `sys_env_exit`（`kern/syscall_all.c`）**：将 `code` 存入 `curenv->env_exit_code`，打印 `"[%08x] destroying %08x\n"` 并调用 `env_destroy(curenv)`（`env_free` 会自动将其记入 `exit_hist`）；
> 2. **`(2/3)` `sys_chdir`（`kern/syscall_all.c`）**：逐字节用 `is_illegal_va` 校验用户传入的 `path` 字符串地址合法性，确认路径非空、以 `'/'` 开头且长度 `< sizeof(curenv->env_cwd)` 后拷贝至 `curenv->env_cwd`；
> 3. **`(3/3)` `waitpid`（`user/lib/wait.c`）**：轮询 `syscall_yield()` 直至 `envs[ENVX(envid)]` 退出（`env_id != envid || env_status == ENV_FREE`），再通过 `syscall_get_exit_code(envid, &code)` 查回退出码写入 `*status`。

> **Thinking EL2.1**
> 为什么 `exit_hist` 必须对比完整的 32 位 `env_id`（包含高位的生成号 `asid/generation`），而不能只用低 10 位的槽下标 `ENVX(envid)` 作为索引直接覆盖？

---

## EL02.3 用户态动态内存分配器（`malloc / free`）

没有 `malloc` 和 `free`，写稍微复杂一点的用户程序（尤其是 EL04 的 C 编译器）都会非常痛苦。我们先在用户虚拟地址空间中挑选一段干净的连续区间作为**用户堆区（User Heap）**：

```text
0x00400000  UTEXT       代码段 / 数据段 / BSS
0x0FFFF000  REQVA       fsipc 临时请求页
0x10000000  UHEAP_BASE  ┌──────────────────────────────┐
   ...                  │   User Heap (malloc / free)  │  (最大 256 MiB，按需分页映射)
0x20000000  UHEAP_MAX   └──────────────────────────────┘
0x20000000  DISKMAP     fs_serv 磁盘块映射区（普通用户进程不使用）
0x5FC00000  FDTABLE     文件描述符表
0x60000000  FILEBASE    打开文件缓存页
0x7F3FE000  USTACKTOP   用户正常栈顶
```

`[0x10000000, 0x20000000)` 这 256 MiB 区间对所有普通用户进程和 `fs_serv` 都完全空闲、互不冲突！

### 双向空闲块链表与按页扩容设计

在 `user/lib/malloc.c` 中，我们可以使用经典的 **16 字节对齐显式/双向块链表** 设计：

```text
┌─────────────────────────────────────┬───────────────────────────────┐
│ struct BlockHdr (16 Bytes, 16B 对齐) │      Payload (16B 倍数)        │
│   size_t size;                      │  ◄── malloc() 返回给用户的指针  │
│   struct BlockHdr *prev;            │                               │
│   struct BlockHdr *next;            │                               │
│   u_int magic_free;                 │                               │
└─────────────────────────────────────┴───────────────────────────────┘
```

核心操作只有四步：
1. **查找与分割（First-Fit + Split）**：遍历链表寻找 `free == 1 && b->size >= aligned_size` 的块；若剩余空间足够放下 `sizeof(BlockHdr) + 16`，则切分出一个新的空闲尾块插入后方；
2. **向内核按页扩容（`heap_grow`）**：若没有足够大的空闲块，计算所需页数 `ROUND(need, BY2PG)`，逐页调用 `syscall_mem_alloc(0, (void *)heap_brk, PTE_U | PTE_R | PTE_W | PTE_D)` 推进 `heap_brk`（注意**不要**带 `PTE_LIBRARY`，这样 `fork()` 时堆内存会自动遵循写时复制 COW 隔离！）；若旧链表尾块恰好也是空闲块，可直接原地扩大其 `size`；
3. **释放与前后合并（Coalesce）**：`free(ptr)` 校验魔数防重复释放/野指针后置为空闲；检查 `b->next` 和 `b->prev` 在虚拟地址上是否紧邻且同样空闲，若是则直接合并为一个大块，彻底消除外部碎片；
4. **`calloc` 与 `realloc`**：`calloc(nmemb, size)` 检查乘法溢出后调用 `malloc` + `memset(..., 0, ...)`；`realloc(ptr, size)` 若原块本身或合并紧邻空闲后继块后已够大则原地调整，否则分配新块、`memcpy` 旧数据并 `free(ptr)`。

> **Exercise EL2.2** 实现用户态堆内存分配器 `malloc` 与 `free`（`user/lib/malloc.c`，共 2 空）
> 1. **`(1/2)` `malloc(size_t size)`**：将大小向上对齐至 16 字节（`ALIGN16`），遍历 `heap_head` 执行 First-Fit 查找（校验 `HDR_MAGIC` 并调用 `split_block` 分割富余尾部）；若无合适空闲块则调用 `heap_grow(need)` 按页扩容后再分割返回；
> 2. **`(2/2)` `free(void *ptr)`**：校验指针范围、`HDR_MAGIC` 与防重复释放，置 `b->free = 1`，并分别检查 `b->next`（前向合并）与 `b->prev`（后向合并）是否在虚拟地址上紧邻且空闲，合并消除碎片（完成后运行内置的 `testmalloc` 验证！）。

---

## EL02.4 相对路径解析与命令搜索

有了内核里的 `env->env_cwd`，我们还需要在用户库新增路径规范化模块 `user/lib/path.c`：

- `int resolve_path(const char *in, char *out)`：
  - 若 `in` 以 `'/'` 开头，从根开始解析；否则先将 `env->env_cwd` 作为起始栈底；
  - 按 `'/'` 切分路径分量：遇到空分量或 `"."` 跳过；遇到 `".."` 弹出上一级目录（已在根 `"/"` 时保持为根）；其余正常压入路径栈；
  - 最终输出不带多余尾部 `'/'` 的规范绝对路径（如在 `/work/sub` 下解析 `../a/./b` 得到 `/work/a/b`）。
- `char *getcwd(char *buf, size_t size)`：读取 `env->env_cwd`；
- `int chdir(const char *path)`：先调用 `resolve_path`，再用 `stat()` 确认目标存在且 `st_isdir == 1`，最后调用 `syscall_chdir(resolved)`。

接着改造用户态文件与进程启动入口，让所有命令天然支持相对路径：
1. `user/lib/file.c` 中的 `open()` 与 `remove()`：先经 `resolve_path` 转为绝对路径再发给 `fsipc`；同时在 `open()` 中若传入 `O_APPEND`，打开成功后自动 `seek(fd, f_size)`；
2. `user/lib/spawn.c` 中的 `spawn()`：
   - 若 `prog` 含 `'/'`（如 `./hello` 或 `/bin/cc`），按 `resolve_path`（以及追加 `.b` 后缀）查找；
   - 若 `prog` 不含 `'/'`（如在 `/work/sub` 子目录下直接敲 `ls`），先尝试当前目录，找不到时**自动回退到根目录 `/prog` 和 `/prog.b`**！这样无论你 `cd` 到哪一层目录，系统的所有命令依然随叫随到。

> **Exercise EL2.3** 实现相对路径规范化函数 `resolve_path`（`user/lib/path.c`，共 1 空）
> 在 `user/lib/path.c` 中补全 `resolve_path(const char *path, char *out)`（`open`、`remove`、`chdir` 与 `spawn` 均已接入该函数）：结合 `env->env_cwd` 按 `'/'` 切分路径分量，跳过空分量与 `"."`，遇到 `".."` 弹出上一级目录（在根 `"/"` 处保持为 `"/"`），输出规范绝对路径。

---

## EL02.5 ANSI 行编辑器、历史记录与 Tab 自动补全

### 1. 控制台原始模式（Raw Mode）

翻看 `user/lib/console.c` 的 `cons_read()`，你会发现原版代码每从 `syscall_cgetc()` 读到一个字节，就立刻无条件 `debugf("%c", c)` 回显到屏幕上。这在交互式行编辑时是致命的——当你按下左方向键时，终端发送的是 3 字节序列 `\x1b`、`[`、`D`，如果直接回显甚至当成普通字符塞进缓冲区，光标不仅会乱跳，输入行里还会混进乱码！

因此我们在 `user/lib/console.c` 中增加一个开关 `void cons_set_raw(int raw)`：
- 当 `cons_raw_mode == 0`（默认标准模式，供 `cat` 或普通程序读标准输入时使用）：保留原有的回显与 `\r -> \n` 行为；
- 当 `cons_raw_mode == 1`（行编辑原始模式）：`cons_read` **不做任何自动回显**，原样把每个字节（包括 `\r`、`\x7f`、`\x1b`、Ctrl 组合键）交给上层行编辑器 `readline_edit()` 处理！

### 2. ANSI 转义序列与行内重绘

在 `user/lib/readline.c` 中，我们维护当前输入缓冲 `buf[0..len)` 以及光标位置 `pos`（`0 <= pos <= len`）。每当在行中间插入或删除字符、切换历史命令时，都可以用一条极其干净的 VT100 重绘原语刷新整行而不留残影：

```c
static void redraw_line(const char *prompt, const char *buf, int len, int pos) {
    printf("\r%s%s\x1b[K", prompt, buf); // \r 回到行首重印提示符与内容，\x1b[K 清除光标到行尾残影
    if (len > pos) {
        printf("\x1b[%dD", len - pos);   // 将终端光标左移回逻辑位置 pos
    }
}
```

需要解析的常用按键与转义序列对照表如下：

| 按键 | 字节序列 | 行为 |
| :--- | :--- | :--- |
| `Enter` | `\r` 或 `\n` | 换行，退出原始模式并返回当前行 |
| `Backspace` | `0x7f` 或 `\b` | 删除光标前字符（`pos - 1`）并重绘 |
| `Ctrl-A` / `Home` | `0x01` / `\x1b[H` / `\x1b[1~` | 光标跳至行首（`pos = 0`） |
| `Ctrl-E` / `End` | `0x05` / `\x1b[F` / `\x1b[4~` | 光标跳至行尾（`pos = len`） |
| `Ctrl-U` / `Ctrl-K` | `0x15` / `0x0b` | 删除行首至光标 / 删除光标至行尾 |
| `Ctrl-L` | `0x0c` | 发送 `\x1b[2J\x1b[H` 清屏并重绘当前行 |
| `Ctrl-C` | `0x03` | 打印 `^C\n`，清空放弃当前输入行 |
| `←` / `→` | `\x1b[D` / `\x1b[C` | `pos--` / `pos++` 行内移动光标 |
| `Delete` | `\x1b[3~` | 删除光标所在位置字符并重绘 |
| `↑` / `↓` | `\x1b[A` / `\x1b[B` | 在 32 条环形历史记录中上下切换（首次按 `↑` 时保存当前未提交草稿行） |
| `Tab` | `\t` | 触发补全回调 `completer(buf, pos, matches, max)` |

### 3. `Tab` 自动补全逻辑

当用户按下 `Tab` 时，Shell 传入的补全回调 `sh_completer` 检查光标前的当前词：
- 若位于**命令位置**（行首，或紧跟在 `|`、`;`、`&&`、`||` 之后且不含 `'/'`）：扫描所有内置命令名、根目录 `/` 下的 `.b` 可执行名（自动去掉 `.b` 后缀）以及当前目录项；
- 若位于**参数位置**（或包含 `'/'`）：切分出目录前缀与文件名前缀，打开目标目录扫描匹配的 `struct File`，目录项自动补 `'/'`；
- **唯一匹配**：直接补齐剩余字符（非目录时末尾自动补一个空格）；
- **多个匹配**：自动补齐所有候选的**最长公共前缀（LCP）**；若已无公共前缀可扩展，则换行打印所有候选项并重绘当前输入行！

> **Exercise EL2.4** 实现原始控制台回显控制与 ANSI 转义序列行编辑（`user/lib/console.c` & `user/lib/readline.c`，共 2 空）
> 1. **`(1/2)` `cons_read`（`user/lib/console.c`）**：仅在 `!cons_raw_mode` 时自动回显输入字符，防止原始模式下方向键转义序列污染终端显示；
> 2. **`(2/2)` `readline_edit`（`user/lib/readline.c`）**：补全 `c == 0x1b`（ESC）分支，解析 `\x1b[A` / `\x1b[B`（上下切换历史记录，首次按上键时把当前草稿存入 `saved_line`）、`\x1b[C` / `\x1b[D`（左右移动光标）以及 `Home` / `End` / `Delete (3~)`。

---

## EL02.6 现代化 Shell 语法与实用工具集

### 1. 升级 `user/sh.c` 执行引擎

原版 Lab6 的 `sh.c` 采用“每读到一个 `|` 就在当前进程直接 `fork`”的单遍写法，这种结构很难干净地拿到整条管道的退出码来实现 `&&` / `||`，也没法让 `cd` / `export` 这类**必须在父 Shell 自身进程内执行**的内置命令生效。

因此建议把 `user/sh.c` 重构为清晰的三层流水线：

```text
输入行 raw_line
  └─► 1. 词法切分 (next_token)
        识别 WORD（保留单双引号）、<、>、>>、|、&&、||、;、&、#注释
  └─► 2. 按 ; / & / && / || 拆分为若干条 Pipeline
        根据上一条命令的 last_status 判断当前 && / || 分支是否短路跳过！
  └─► 3. 对即将执行的 Pipeline 做逐词变量展开与去引号 (expand_pipeline)
        ├─ 单引号 '...' 内原样保留，不展开 $
        ├─ 双引号 "..." 与裸词展开 $VAR、${VAR}、$?（上条退出码）、$$（当前 Shell env_id）
        └─ 执行 exec_pipeline：
             • 单命令且为内置命令（cd/pwd/export/unset/env/history/clear/help/exit/true/false）
               ──► 直接在 Shell 父进程内执行并更新 last_status！
             • 外部命令或多级管道 cmd1 | cmd2 | cmd3
               ──► 建立 pipe，fork 子进程执行重定向与 spawn，父进程 waitpid 收集最后一个阶段的退出码！
```

> **Thinking EL2.2**
> 为什么变量展开（尤其是 `$?` 和 `$VAR`）**必须**推迟到每条子命令真正即将执行时按需展开，而不能在整行刚读入 `eval_line()` 时一次性对整行字符串做完展开？试分析执行下面两条命令时的差异：
> 1. `false && echo bad ; echo $?`
> 2. `export GREET='hello gmos' && echo "$GREET"`

### 2. 编写 Unix 核心命令行工具集

为了让你在 GMOS 终端里拥有接近真实 Linux 的日常操作手感，在 `user/` 下补充以下实用工具（并更新 `user/ls.c` 使其无参数时默认列出 `"."` 当前目录而不是写死 `"/"`）：

| 工具源码 | 核心实现要点 |
| :--- | :--- |
| `user/ps.c` | 遍历只读 `envs[NENV]`，打印非 `ENV_FREE` 进程的 `ENVID`、`PARENT`、`CPU`、`STATUS`（`RUNNING`/`RUNNABLE`/`BLOCKED`）、`RUNS` 与 `CWD` |
| `user/free.c` | 遍历只读 `pages[]`，统计物理内存总页数、已用页与空闲页（同时按 KiB 与 Pages 显示） |
| `user/mkdir.c` | 支持 `-p` 递归创建多级父目录（逐级切分 `'/'` 调用 `open(sub, O_CREAT \| O_MKDIR)`） |
| `user/rm.c` | 支持 `-f`（忽略不存在）与 `-r`（若 `stat` 为目录则递归读取 `struct File` 删除子项后再删自身） |
| `user/touch.c` | `open(path, O_CREAT \| O_RDWR)` 后立即 `close` |
| `user/cp.c` | 打开源与目标（`O_CREAT \| O_TRUNC \| O_WRONLY`），按 1024B 缓冲循环 `read/write` |
| `user/mv.c` | 先拷贝数据（或支持目录递归迁移）再 `remove` 源文件 |
| `user/head.c` | 支持 `-n <lines>`（默认 10 行），从文件或标准输入（`fd 0`）截取前 N 行，可接在管道后 |
| `user/wc.c` | 支持 `-l` / `-w` / `-c`，统计文件或标准输入的行数、词数、字节数及多文件 `total` |
| `user/grep.c` | 支持 `-i`（忽略大小写）、`-n`（打印行号）、`-v`（反向匹配），无文件参数时过滤标准输入 |

> **Exercise EL2.5** 实现 Shell 变量/引号展开与 `&&` / `||` 短路惰性求值（`user/sh.c`，共 2 空）
> 1. **`(1/2)` `expand_word`（`user/sh.c`）**：剥离单/双引号定界符，在非单引号区间内展开 `$?`（`last_status`）、`$$`（`env->env_id`）以及 `$VAR` / `${VAR}`（`var_get`）；
> 2. **`(2/2)` `eval_line`（`user/sh.c`）**：根据前序连接符 `next_cond`（`TOK_AND` / `TOK_OR`）与 `last_status` 判断当前管道是否短路跳过；仅在真正执行前惰性调用 `expand_pipeline` 并执行 `exec_pipeline(&pl, bg)` 更新 `last_status`，随后推进连接符状态。
>
> *注：10 个常用 Unix 命令行工具（`ps`、`free`、`mkdir`、`rm`、`touch`、`cp`、`mv`、`head`、`wc`、`grep`）与 `sh_completer` Tab 补全已在 `el-02` 分支中随附，完成上述填空后即可在终端中畅快体验！*

---

## EL02.7 实验正确结果

编译并启动 4 核 QEMU：

```bash
make clean && make all
make run SMP=4
```

进入系统后可以看到全新的彩色提示符与欢迎横幅，依次测试各项新特性：

```text
:::::::::::::::::::::::::::::::::::::::::::::::::::::::::::::
::                                                         ::
::               GMOS Modern Shell (EL02)                  ::
::     Line Editing | History | Tab | && || >> | $VAR      ::
::                                                         ::
:::::::::::::::::::::::::::::::::::::::::::::::::::::::::::::

gmos:/$ testmalloc
testmalloc: starting heap allocator tests...
testmalloc passed!

gmos:/$ false && echo bad ; echo RC=$?
RC=1

gmos:/$ export GREET='hello gmos' && echo "$GREET !"
hello gmos !

gmos:/$ mkdir -p /work/sub && cd /work/sub && pwd
/work/sub

gmos:/work/sub$ echo line1 > a.txt && echo line2 >> a.txt
gmos:/work/sub$ grep -i -n LINE2 a.txt
2:line2

gmos:/work/sub$ wc -l a.txt
      2 a.txt

gmos:/work/sub$ ps
   ENVID    PARENT  CPU    STATUS      RUNS  CWD
00002000  00001802    -    RUNNABLE  333952  /work/sub
00001001  00000000    -    BLOCKED     2402  /
00001802  00000800    -    RUNNABLE  484644  /
00016003  00002000    -    RUNNABLE     153  /work/sub
00016804  00016003    0    RUNNING        1  /work/sub
Total active environments: 5

gmos:/work/sub$ free
              total        used        free
Mem (KiB):    65536       10228       55308
Pages:        16384        2557       13827
```

同时在交互终端中手动体验：
- 输入 `testmal` 后按 `Tab`：自动补全为 `testmalloc `；
- 输入 `cat m` 后连按 `Tab`：自动列出 `motd` 等候选或补全公共前缀；
- 按 `↑` / `↓` 方向键：顺滑回溯刚才执行过的历史命令；
- 按 `←` / `→`、`Home` / `End`、`Backspace`：在命令行中间任意插入或修改字符，无残影花屏。

---

## EL02.8 任务列表

- [ ] **Exercise EL2.1**（`kern/syscall_all.c` & `user/lib/wait.c`，`1/3`~`3/3`）：实现 `sys_env_exit`、`sys_chdir` 与 `waitpid`
- [ ] **Exercise EL2.2**（`user/lib/malloc.c`，`1/2`~`2/2`）：实现 16B 对齐堆分配器 `malloc` 与双向合并 `free`，通过 `testmalloc`
- [ ] **Exercise EL2.3**（`user/lib/path.c`）：实现相对/绝对路径规范化 `resolve_path`
- [ ] **Exercise EL2.4**（`user/lib/console.c` & `user/lib/readline.c`，`1/2`~`2/2`）：实现原始模式回显抑制与 ANSI 方向键/历史回溯行编辑
- [ ] **Exercise EL2.5**（`user/sh.c`，`1/2`~`2/2`）：实现单双引号/`$VAR`/`$?` 展开与 `&&` / `||` 短路惰性执行引擎

## EL02.9 实验思考

- **Thinking EL2.1**：退出码环形缓存为何必须匹配完整的 32 位 `env_id` 而非槽下标
- **Thinking EL2.2**：复合命令行（`;` / `&&` / `||`）中变量惰性展开的必要性分析
