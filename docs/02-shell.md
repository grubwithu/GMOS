# M2：更现代化的 Shell 与用户态基础设施开发设计

## 1. 目标

把当前的教学版 `sh` 升级为交互顺手、贴近日常 Unix 体验的现代微型 Shell，并同步补齐后续 ext4（M3）和 `cc`（M4）依赖的用户态基础设施（动态堆 `malloc/free`、进程退出码、当前工作目录）。

---

## 2. 用户态基础设施补齐

### 2.1 动态堆分配（`malloc / calloc / realloc / free`）
- **现状**：用户库无堆分配器，所有缓冲区只能静态数组或手动 `syscall_mem_alloc`。
- **方案**：
  - 在 `user/user.lds` 末尾符号 `end` 之上划定用户堆区（如 `UHEAPBASE = ROUND(end, BY2PG)` 向上增长，上限低于 `FDTABLE = 0x5FC00000`）；
  - 实现 `user/lib/malloc.c`：基于隐式/显式空闲链表（带合并与分割），按页调用 `syscall_mem_alloc` 扩展堆顶 `brk`；
  - 对外提供 `malloc` / `calloc` / `realloc` / `free`，在 `user/include/lib.h`（及后续简化 `<stdlib.h>`）声明。

### 2.2 进程退出码与 `waitpid`
- **现状**：`exit()` 不带参数，`wait(envid)` 不返回退出码，无法实现 `$?`、`&&`、`||`。
- **方案**：
  - `struct Env` 增加 `int env_exit_code` 与僵尸态/保留期（或通过新增 `SYS_env_exit(int code)` 将退出码记录在 `envs[ENVX(id)].env_exit_code` 中，在 `env_free` 清槽前或由父进程 `waitpid` 读取）；
  - 最简且零兼容性破坏的做法：`env_exit_code` 存在 `struct Env` 中，由 `SYS_set_exit_code` 或 `sys_env_destroy` 参数写入，且在 `env_free` 时保留 `env_exit_code`（仅当新进程 `env_alloc` 复用该槽时覆写），`waitpid(envid, &status)` 在 `env_status == ENV_FREE` 时读出 `status`（更严谨可引入 `ENV_ZOMBIE` 由父进程回收，避免极端高并发槽位被瞬间复用）。

### 2.3 当前工作目录（CWD）与相对路径解析
- **现状**：所有路径都默认相对 `/` 或写死路径，没有 `cd` / `pwd`。
- **方案**：
  - 在 `struct Env` 或用户态共享库页（`PTE_LIBRARY` 或 `spawn` 继承的 `env_cwd[MAXPATHLEN]`）维护当前工作目录，默认 `"/"`；
  - 统一路径规范化函数 `resolve_path(const char *path, char *out)`：处理 `.`、`..`、相对路径与绝对路径；
  - `open` / `stat` / `remove` / `spawn` 自动经过路径规范化；Shell 内置 `cd`（校验目标为目录后更新 CWD）与 `pwd`。

---

## 3. 现代交互式 Shell 特性

### 3.1 控制台原始模式与行编辑器（`user/lib/readline.c`）
- 修改 `user/lib/console.c`：
  - 将 `cons_read` 中的硬编码回显改为可选开关（或新增 `cons_set_raw(int raw)`），交互式编辑时由 Shell 自行控制回显与 ANSI 转义序列输出。
- 支持标准 ANSI / VT100 终端快捷键：
  - `←` / `→`（`ESC [ D` / `ESC [ C`）：行内左右移动光标
  - `↑` / `↓`（`ESC [ A` / `ESC [ B`）：浏览命令历史（环形历史缓冲，保存最近 64 条）
  - `Home` / `End` / `Ctrl-A` / `Ctrl-E`：跳到行首 / 行尾
  - `Backspace` / `Delete`：光标位置删除并重绘尾部字符
  - `Ctrl-U` / `Ctrl-K`：清空行首到光标 / 光标到行尾
  - `Ctrl-L`：清屏并重绘当前提示符与输入行
  - `Ctrl-C`：中断当前输入行（或向前台子进程发终止信号/销毁前台进程组）
  - `Tab`：自动补全（首个词补全 `/` 或 `/bin` 下的可执行命令，后续词补全当前目录文件/子目录名；多候选时列出所有匹配项）

### 3.2 Shell 语法与内置命令
- **提示符**：彩色提示符显示当前目录，例如 `gmos:/$ `。
- **新增语法**：
  - `&&`（前一条退出码为 0 才执行后一条）与 `||`（非 0 才执行）
  - `>>`（追加写重定向，打开后 `seek` 到文件尾）
  - 环境变量与变量展开：`export KEY=VAL`、`unset KEY`、`$KEY`、`$?`（上条命令退出码）
  - 保留已有的 `|` 多级管道、`<` / `>` 重定向、`;`、`&`、单双引号与 `#` 注释
- **内置命令**：`cd`、`pwd`、`export`、`unset`、`env`、`history`、`clear`、`help`、`exit`

### 3.3 实用命令行工具集（`user/`）
| 命令 | 功能说明 |
| :--- | :--- |
| `ps` | 读取 `UENVS` 打印所有活跃进程的 `ENVID`、`PARENT`、`STATUS`、`RUNS` |
| `free` | 读取 `UPAGES` 统计总内存、已用页、空闲页（KiB） |
| `mkdir` | 创建目录（`open(path, O_CREAT | O_MKDIR)`） |
| `rm` | 删除文件/空目录（支持多个参数与 `-f`） |
| `touch` | 创建空文件或刷新文件 |
| `cp` | 复制文件 |
| `mv` | 移动/重命名文件（基于复制+删除或后续 ext4 原生 rename） |
| `head` | 查看文件或标准输入前 N 行（`-n`） |
| `wc` | 统计行数、词数、字节数（`-l` / `-w` / `-c`） |
| `grep` | 简单子串/行匹配过滤（`-n` / `-v`） |

---

## 4. 验收标准

1. 通过自动化脚本模拟 ANSI 键盘序列（方向键、行内编辑、上下历史、Tab 补全、Ctrl-L），验证交互编辑行为准确无花屏；
2. 验证 `&&` / `||` / `$?` / `>>` / `export` / `$VAR` / `cd` / `pwd` 全部正确；
3. 验证 `ps`、`free`、`mkdir`、`rm`、`cp`、`mv`、`touch`、`head`、`wc`、`grep` 与管道组合工作正常；
4. 新增 `testmalloc` 测试动态分配、合并、扩容与释放，无内存越界或泄漏。
