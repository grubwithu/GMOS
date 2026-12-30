# Extra Lab 04：极简教学级 RV32 `cc` 编译器

> **挖空起始分支**：`el-04`（完成 EL03 提交后执行 `git merge el-04` 合入本关脚手架，用 `grep -rn "Exercise EL4" user` 查看全部 10 处填空）
> **标准答案分支**：`feat/el-04`（卡壳或验收后可执行 `git diff el-04..feat/el-04 -- user` 对照本关填空标准答案）

---

## EL04.1 实验目的

1. 在自己亲手移植的操作系统上跑起一个自己亲手写的 C 语言编译器——体验系统编程最纯粹的闭环感：在 GMOS Shell 里敲下 `cc hello.c -o hello && ./hello`，看着它直接编译出原生 RISC-V 32 ELF 可执行文件并跑起来；
2. 掌握类似 `c4` / `chibicc` 体量的**单遍递归下降 C 编译器**整体架构：无需外部汇编器（`as`）和复杂目标文件链接器（`ld`），直接从 C 源码生成 RV32IM 机器码与标准 ELF32 文件；
3. 掌握 RISC-V 32（`rv32im`, `ilp32`）6 种 32 位定长指令编码格式、`LUI + ADDI` 32 位立即数合成、分支跳转回填（Backpatching）以及代码/数据段重定位；
4. 理解 C 编译器的两个核心工程技巧：**`ExprVal` 左值地址/右值分离不变式**（轻松搞定多级指针、`a[i]`、`s.f`、`p->f`、`*p++`、复合赋值）与**参数寄存器连续栈溢出布局**（零特殊语法糖直接支持变参 `printf`）；
5. 理解微内核用户态程序的运行时自举：仅用 2 条机器指令的 `__syscall` 原语，用 C 语言本身写出覆盖控制台、管道（`|`）、ext4 文件读写与 `malloc/free` 的内置运行时 Prelude。

---

## EL04.2 整体编译管线与模块划分

为了保持代码精炼易读（总计约 1800 行纯 C，不依赖任何第三方库），我们将编译器拆分为 1 个主文件加 3 个清晰的头文件模块：

```text
user/
 ├── cc.c               # 词法分析 + 预处理 (#include/#define) + 符号表 + 递归下降语法与代码生成
 └── cc/
      ├── rv32_emit.h   # RV32IM 32 位机器指令编码器、立即数拆分、跳转回填与重定位表
      ├── runtime.h     # 内置 GMOS 微内核 C 运行时 Prelude 源码字符串（随用户代码一并编译！）
      └── elf_out.h     # 标准双 PT_LOAD 段页对齐 ELF32 可执行文件写出器
```

编译单个 `.c` 文件的完整流水线只有一趟扫描：

```text
[栈顶] 内置运行时 cc_runtime_prelude  ──┐
[栈底] 用户源码 infile.c (+ #include) ──┴─► 统一输入游标栈 SrcFrame[]
                                                │
                                                ▼
                              词法分析 next_tok() + #define 宏透明展开
                                                │
                                                ▼
                              递归下降语法分析 parse_top_level() / parse_stmt() / parse_expr()
                                 ├─ 函数与指令 ──► cc_code[]   (记录 CallReloc / DataReloc)
                                 ├─ 字符串/初值 ──► cc_data[]
                                 └─ 未初始化全局 ─► cc_bss_len
                                                │
                                                ▼
                              末尾重定位回填 (计算 DATA_VADDR / BSS_VADDR，回填 JAL 与 LUI+ADDI)
                                                │
                                                ▼
                              cc_write_elf() 写出 ELF32 (0x00400000 RX 段 + 下一页 RW 段)
```

> **Note EL4.1（为什么用“内置 C 运行时源码”而不是硬编码一堆十六进制机器码？）**
> 既然我们写的本来就是一个 C 编译器，与其手工把 `printf`、`malloc`、`open`、`write` 汇编成几百行没人看得懂的十六进制数组塞进 `.text`，不如只用机器码发射最底层的 4 条 `_start` 指令和 **2 条指令的 `__syscall`（`ecall; ret`）**，然后把整个运行时库直接写成干净的 C 代码字符串 `cc_runtime_prelude` 压在输入栈顶，让 `cc` 自己把它编译进目标程序！这样不仅代码一目了然，还能自动验证你的编译器足以编译真实的系统级 C 代码。

---

## EL04.3 RV32IM 机器码发射器与重定位表（`user/cc/rv32_emit.h`）

RISC-V 32 基础整数指令集（RV32I）加上乘除法扩展（RV32M）全部是规整的 **32 位定长小端指令**，只需实现 6 个位拼接内联函数（`rv_r`、`rv_i`、`rv_s`、`rv_b`、`rv_u`、`rv_j`）即可覆盖编译器所需的全部指令。这里有三个极易踩坑的硬件细节：

### 1. `LUI + ADDI` 加载任意 32 位常量的 `+ 0x800` 符号扩展补偿

RISC-V 的 `ADDI rd, rs1, imm12` 会对 12 位立即数做**有符号扩展**（`[-2048, +2047]`）。这意味着当一个 32 位地址或常量的第 11 位为 `1`（即 `val & 0xFFF >= 0x800`，例如 `0x5FC00FFC`）时，`ADDI` 实际加上的是一个**负数**（`-4`）！因此高 20 位必须提前加 `1`（即 `(u + 0x800U) >> 12`）来抵消低 12 位的负号借位：

```c
static inline void split_hi_lo(int32_t val, uint32_t *hi20, int32_t *lo12) {
    uint32_t u = (uint32_t)val;
    *hi20 = ((u + 0x800U) >> 12) & 0xFFFFFU;
    int32_t lo = (int32_t)(u & 0xFFFU);
    if (lo >= 0x800) lo -= 0x1000;
    *lo12 = lo;
}
```

### 2. 用 `BNE/BEQ + JAL` 彻底告别 ±4 KiB 短条件跳转溢出

RISC-V 的 B-type 条件分支（`beq` / `bne`）寻址范围只有 ±4 KiB，一旦某个 `if` 或 `while` 循环体稍微长一点就会偏移溢出，而且还要分别写 B-type 和 J-type 两套回填函数。一个非常经典的编译器技巧是把 `emit_jz()`（当 `a0 == 0` 时跳转）展开为两条指令：

```asm
bne  a0, zero, +8     # 若 a0 != 0，跳过下面这条 jal（固定偏移 +8 字节）
jal  zero, 0          # 若 a0 == 0，执行 J-type 长跳转（±1 MiB 范围，统一回填此条！）
```

这样全编译器所有的 `if/else`、`while`、`for`、`do-while`、`&&`、`||`、`?:`、`break`、`continue`、`return` **全部统一使用同一个 `patch_jmp(jal_idx, target_idx)` 回填 J-type 指令**，寻址范围高达 ±1 MiB！

### 3. 单遍编译的两张重定位表

在单遍编译函数体时，我们还不知道 `.text` 最终有多长，也就不知道紧跟在 `.text` 下一页的 `.data` 和 `.bss` 虚拟基址是多少；同样，函数也可能调用后文才定义的函数。因此只需记录两张轻量重定位表：
- `CallReloc { code_idx, sym_idx }`：调用函数时先发射 `jal ra, 0`，全文件解析完后按目标函数的 `fn->val`（入口指令下标）统一 `patch_jmp`；
- `DataReloc { code_idx, offset, is_bss }`：引用全局变量或字符串字面量时先发射固定 2 条指令占位 `emit_li_fixed2(RV_A0, 0)`，全文件解析完算出 `data_vaddr = 0x00400000 + ROUND(text_bytes, 4096)` 和 `bss_vaddr` 后，统一调用 `patch_li_fixed2` 回填真实虚拟地址！

> **Exercise EL4.1** 补全 RV32 立即数拆分、长条件跳转回填与 ELF32 程序头（`user/cc/rv32_emit.h` & `user/cc/elf_out.h`，共 3 空）
> 1. **`(1/3)` `split_hi_lo`（`user/cc/rv32_emit.h`）**：实现带 `+ 0x800U` 符号扩展补偿的 32 位常量高低位拆分（`hi20` 与 `[-2048, +2047]` 的有符号 `lo12`）；
> 2. **`(2/3)` `emit_jz` & `patch_jmp`（`user/cc/rv32_emit.h`）**：在 `emit_jz` 中发射 `bne a0, zero, +8` + `jal zero, 0` 组合长跳转并返回 `jal` 下标；在 `patch_jmp` 中保留原指令 `rd` 寄存器号并按 `(target_idx - jal_idx) * 4` 字节偏移回填 J-type 指令；
> 3. **`(3/3)` `cc_write_elf`（`user/cc/elf_out.h`）**：填写两个按 `BY2PG`（4096）页对齐的 `Elf32_Phdr`：`ph[0]`（`PF_R | PF_X` 代码段，虚拟地址 `0x00400000`，文件偏移 `0x1000`）与 `ph[1]`（`PF_R | PF_W` 数据+BSS 段，虚拟地址 `data_vaddr`，`p_filesz = data_filesz`，`p_memsz = data_memsz`）。

> **Thinking EL4.1**
> 结合 GMOS `user/lib/spawn.c` 中的 `spawn_mapper()` 实现，想一想：如果把 `.text`（RX）和 `.data`（RW）两个 `PT_LOAD` 段的虚拟地址安排在**同一个 4 KiB 页面内**（没有按 `4096` 页对齐分开），`spawn()` 加载该 ELF 时会发生什么严重后果？

---

## EL04.4 统一输入栈词法分析、预处理与类型编码

### 1. 用单个 `SrcFrame` 栈同时解决 Prelude、`#include` 与 `#define`

在 `user/cc.c` 中定义一个输入游标栈 `src_stack[MAX_SRC_STACK]`：
- 启动编译时，先把用户源码 `user_src` 压入栈底，再把内置运行时 `cc_runtime_prelude` 压入栈顶——词法分析器天然先编译完运行时，无缝过渡到用户源码！
- 遇到 `#include "foo.h"` 时：打开并读入头文件内容，直接 `push_source()` 压栈；读到 `'\0'` 时 `pop_source()` 自动回到外层文件对应行号！（对 `<stdio.h>`、`<stdlib.h>`、`<string.h>`、`<unistd.h>` 等标准头可直接识别跳过，因为声明已在 Prelude 中提供。）
- 遇到 `#define NAME BODY` 时：存入宏表；后续词法分析扫到标识符命中 `NAME`（且当前栈中未在展开该宏以防递归死循环）时，直接把 `BODY` 作为一帧 `push_source()` 压栈！一行特殊 token 拼接代码都不用写，天然支持宏体里包含任意表达式或类型！

### 2. 简洁强大的整数位段类型编码

如何用一个 `int` 同时表示基础类型、`struct` 以及任意级指针（`char **`、`struct Node *`）？
- 低 8 位（`0..7`）表示基础类型：`TY_VOID = 0`、`TY_CHAR = 1`、`TY_INT = 2`、`TY_STRUCT_BASE + sid`（`16 + sid`）；
- 高位每加一层指针就 **`+ TY_PTR`（`0x100`）**：
  - 判断是否为指针：`ty >= TY_PTR`（所有指针 `sizeof` 均为 `4`）；
  - 取地址 `&`：`ty + TY_PTR`；
  - 解引用 `*` 或下标 `a[i]`：`ty - TY_PTR`；
  - 指针加减整数的步长 `deref_stride(ptr_ty)`：对 `void *` 和 `char *` 为 `1`，对 `int *` / 二级指针为 `4`，对 `struct Node *` 自动等于 `structs[sid].size`！

> **Exercise EL4.2** 实现基于统一输入栈的 `#define` 宏透明展开（`user/cc.c`，共 1 空）
> 在 `user/cc.c` 的词法分析器 `next_tok()` 标识符分支中：调用 `find_macro(tok_ident)` 检查是否命中已定义宏；若命中且 `!macro_is_active(midx)`（防止宏自递归死循环），直接调用 `push_source(macros[midx].body, NULL, ..., midx)` 将宏体压入 `src_stack` 并 `continue` 重新取词！

---

## EL04.5 栈帧约定、左值/右值不变式与控制流生成

### 1. 让变参 `printf` 零魔法工作的 RV32 栈帧布局

我们为每个函数生成如下统一栈帧（`s0` 指向调用前的 `old_sp`，总帧长 `frame_sz` 按 16 字节对齐，在函数结尾用 `patch_li_fixed2` 回填）：

```text
高地址  old_sp (== s0):
         s0 -  4 : 保存返回地址 ra
         s0 -  8 : 保存调用者帧指针 old_s0
         s0 - 12 : 参数 7 (a7)  ▲
           ...                  │ 注意：a0..a7 按地址递增顺序保存在 [s0-40 .. s0-12]！
         s0 - 36 : 参数 1 (a1)  │ 于是 (&param0 + 1) 天然指向 a1, a2, ..., a7 连续数组！
         s0 - 40 : 参数 0 (a0)  ▼
         s0 - 44 : 局部变量 / 局部数组向低地址增长 ...
低地址  sp (== s0 - frame_sz)
```

看清楚 `[s0 - 40 .. s0 - 12]` 的精妙之处了吗？
- 普通函数有 `nparams` 个参数时，序言只需保存 `a0 .. a_{nparams-1}`；
- 当函数声明带有 `...`（如 `int printf(const char *fmt, ...)`）时，序言把 `a0..a7` 全部存到 `s0 - 40 + i * 4`。此时在 `printf` 的 C 代码里写一句 **`int *ap = (int *)(&fmt) + 1;`**，每次 `*ap++` 就依次取出了第 1, 2, ..., 7 个变参！编译器完全不需要内置 `__builtin_va_start`！
- 而在调用点（Caller）求值实参时：从左到右依次求值每个实参并 `emit_push(RV_A0)` 压入运行栈，全部求值完毕后再逆序弹出到 `a0 .. a_{nargs-1}` 并 `jal ra, func`。这样像 `printf("%d\n", fib(n - 1) + fib(n - 2))` 这种实参内部嵌套函数调用的表达式，绝对不会踩坏外层已经算好的参数寄存器！

### 2. 表达式代码生成的黄金法则：`ExprVal { ty, is_lval, is_array }`

写 C 编译器最容易乱成一锅粥的地方就是“什么时候该取变量地址、什么时候该 `lw/lbu` 读值”。只要严格遵守一条不变式，所有运算符都会变得异常清晰：

- **左值（`is_lval == 1`）**：此时累加器 `a0` 中存放的是目标内存单元的**虚拟地址**（尚未加载值）；
- **数组名（`is_array == 1`）**：此时 `a0` 中存放的是数组首地址，类型已退化为元素指针 `elem_ty + TY_PTR`；
- **`to_rval(&v)` 转换函数**：若 `v.is_lval == 1`，根据 `v.ty == TY_CHAR` 发射 `lbu a0, 0(a0)` 或 `lw a0, 0(a0)`，并将 `v.is_lval` 置 `0`！

于是：
- **取地址 `&e`**：要求 `e.is_lval`（或数组），**不调** `to_rval`，直接 `v.ty += TY_PTR; v.is_lval = 0;`（`a0` 里本来就是地址！）；
- **解引用 `*e`**：先 `to_rval(&e)` 把指针值读进 `a0`，然后 `v.ty -= TY_PTR; v.is_lval = 1;`（既能继续被外层 `to_rval` 读值，也能作为 `*p = 1` 的赋值左端！）；
- **下标 `e1[e2]`**：等价于 `*(e1 + e2)`——算出偏移相加后的地址留在 `a0`，置 `v.ty = e1.ty - TY_PTR; v.is_lval = 1;`；
- **成员 `s.f` / `p->f`**：在结构基址 `a0` 上加上 `f->offset`，若该字段不是数组则置 `is_lval = 1`；
- **赋值 `lhs = rhs`**：要求 `lhs.is_lval == 1`，把左端地址 `a0` 压栈，求值 `rhs` 并 `to_rval(&rhs)`，把地址弹回 `t0`，执行 `sb/sw a0, 0(t0)`！

### 3. 单遍不建 AST 如何优雅生成 `for (init; cond; step) body`？

在 `for` 循环里，`step` 在源码中出现在 `body` 之前，但运行时必须在每次 `body` 执行完（或遇到 `continue;`）之后才执行。无需缓存 AST，只需 3 条跳转指令即可单遍原序发射：

```text
      <init 代码>
cond_pc:
      <cond 代码>
      jz   after_pc        # 条件为假跳出循环 (break 也跳到 after_pc)
      jal  body_pc         # 首次进入时跳过 step 直达 body！
step_pc:                   # ◄── 循环体内的 continue 直接跳到这里！
      <step 代码>
      jal  cond_pc         # step 跑完回到 cond 检查
body_pc:
      <body 代码>
      jal  step_pc         # body 跑完跳回 step
after_pc:
```

> **Exercise EL4.3** 实现 `to_rval` 左值/右值转换与指针步长加减算术（`user/cc.c`，共 2 空）
> 1. **`(1/2)` `to_rval`**：当 `v->is_lval` 为真时，处理数组名退化为指针（`v->ty += TY_PTR`）、结构体保持首地址，对标量/指针根据 `v->ty == TY_CHAR` 发射 `emit_lbu(RV_A0, RV_A0, 0)` 或 `emit_lw(RV_A0, RV_A0, 0)` 并清零 `v->is_lval = 0`；
> 2. **`(2/2)` `emit_add_sub_values`**：生成 `T0 + A0` 与 `T0 - A0` 代码，支持 `ptr ± int`（将整数侧按 `deref_stride(ptr_ty)` 缩放，结果类型为指针）与 `ptr - ptr`（字节差值算术右移或除以 `deref_stride`，结果类型为 `TY_INT`）。

> **Exercise EL4.4** 实现单遍三跳转 `for` 循环控制流代码生成（`user/cc.c`，共 1 空）
> 在 `parse_stmt()` 的 `TK_FOR` 分支中，按上方示意图单遍原序发射 `<cond>`（假值 `emit_jz()` 记入 `lc->break_patches`，真值 `j_to_body = emit_jmp()` 跳过 `step`）、`<step>`（设置 `lc->cont_target = step_pc` 供 `continue` 跳转，末尾跳回 `cond_pc`）与 `<body>`（末尾跳回 `step_pc`，循环结束后统一回填 `break_patches`）。

---

## EL04.6 内置微内核运行时（`user/cc/runtime.h`）与示例程序

为了让 `cc` 编译出来的程序不只是只能往串口打字的裸机玩具，而是**真正的 GMOS 一等公民进程**（能接在 Shell 管道 `| head` 后面、能被 `> out.txt` 重定向、能调用 `open/read/write/close` 读写 ext4 文件、能调 `malloc/free`、能向父 Shell 返回 `$?` 退出码），我们在 `user/cc/runtime.h` 中用 C 实现：

1. **进程与基础库**：`getpid`、`yield`、`exit(code)`（退出前自动遍历关闭打开的 `fd` 以刷写 ext4 脏页，再调 `SYS_env_exit(code)`）、`strlen`、`strcmp`、`strcpy`、`memset`、`memcpy`、`atoi`；
2. **微内核三态 `read / write / open / close / seek`**：检查 `FDTABLE`（`0x5FC00000 + fd * 4096`）页是否映射及其 `dev_id`：
   - `'c'`（控制台）：调用 `SYS_print_cons` / `SYS_cgetc`；
   - `'p'`（管道）：直接读写 `FILEBASE`（`0x60000000 + fd * 0x400000`）处的 32 字节环形缓冲 `struct Pipe`，通过 `UPAGES` 计算 `__pageref` 判断对端关闭——**使 `/primes | head -n 5` 和 `/primes | wc -l` 原生工作**！
   - `'f'`（ext4 文件）：通过 `0x0FFFE000` 临时页向 `envs[1]`（`fs_serv`）发送 `FSREQ_OPEN / MAP / SET_SIZE / CLOSE / DIRTY` IPC 请求——**使文件重定向 `/hello > /out.txt` 与程序内文件读写原生工作**！
3. **堆分配器与格式化输出**：管理 `[0x10000000, 0x20000000)` 的空闲链表 `malloc / calloc / free`，以及支持 `%d / %u / %x / %X / %p / %s / %c / %%` 与宽度填充（如 `%08x`、`%-12s`）的 `printf / puts / putchar`。

> **Note EL4.2**
> 为确保 `runtime.h` 中访问内核只读共享区（`UENVS = 0x7F400000`、`UPAGES = 0x7F800000`、`Filefd`）的结构体字节偏移与内核头文件绝对一致，建议在 `user/cc.c` 顶部加上 `_Static_assert`（校验 `sizeof(struct Page) == 12`、`sizeof(struct Env) == 500` 以及 `env_id`、`env_ipc_value`、`env_runs`、`env_cwd`、`f_file.f_size` 的 `__builtin_offsetof`）。这样未来哪怕你修改了 `struct Env`，编译 `cc.b` 时也会第一时间静态报错提醒！

> **Exercise EL4.5** 实现变参友好的参数寄存器栈保存与全局重定位回填（`user/cc.c`，共 2 空）
> 1. **`(1/2)` `parse_top_level` 函数序言**：按地址递增顺序 `s0 - 40 + i * 4` 将参数寄存器 `a0..a_{spill_cnt-1}` 存入栈帧（当 `variadic` 为真时存满 `a0..a7` 共 8 个寄存器，使 `runtime.h` 中 `printf` 的 `(&fmt) + 1` 零魔法工作！），并将具名形参注册进局部符号表 `lsyms[]`；
> 2. **`(2/2)` `main` 末尾重定位**：遍历 `cc_crelocs` 用 `patch_jmp` 回填所有函数调用目标；计算页对齐后的 `data_vaddr` 与 `bss_vaddr`，遍历 `cc_drelocs`（用 `patch_li_fixed2` 回填 `.text` 中的全局数据地址）与 `dprelocs`（回填 `.data` 中的全局指针初值）。完成后在 GMOS 中运行 `testcc` 及 `/examples/*.c` 验收！

> **Thinking EL4.2**
> 在 `cc` 编译 `primes.c` 时，全局数组 `int composite[5000];` 没有显式赋初值，被放入了 `.bss`（只增加 `PT_LOAD #1` 的 `p_memsz`，不增加 `p_filesz`）。这不仅让生成的 ELF 文件体积保持小巧，它是如何保证程序启动时 `composite[]` 全为 `0` 的？请追踪 `lib/elfloader.c` 的 `elf_load_seg` 与内核 `sys_mem_alloc` 说明原因。

---

## EL04.7 实验正确结果

编译并启动 4 核 QEMU：

```bash
make clean && make all
make run SMP=4
```

在 GMOS Shell 中直接现场编译运行 C 程序、测试管道与重定向，甚至用 `echo` 现场写一段 C 代码编译执行：

```text
gmos:/$ ls /examples
/examples/fib.c /examples/fib_cfg.h /examples/hello.c /examples/primes.c /examples/ptr.c

gmos:/$ cc -v /examples/hello.c -o /hello && /hello foo bar
[cc] '/examples/hello.c' -> '/hello': .text=26348 B (6587 insns), .data=75 B, .bss=8 B
Hello from GMOS native RV32IM cc! (pid=0x5004)
argc=3: [0]='/hello' [1]='foo' [2]='bar'

gmos:/$ cc -v /examples/fib.c -o /fib && /fib
[cc] '/examples/fib.c' -> '/fib': .text=26436 B (6609 insns), .data=21 B, .bss=8 B
fib(0) = 0
...
fib(12) = 144

gmos:/$ cc -v /examples/primes.c -o /primes && /primes | head -n 5
[cc] '/examples/primes.c' -> '/primes': .text=26632 B (6658 insns), .data=11 B, .bss=212 B
2
3
5
7
11

gmos:/$ cc -v /examples/ptr.c -o /ptr && /ptr
[cc] '/examples/ptr.c' -> '/ptr': .text=27232 B (6808 insns), .data=34 B, .bss=8 B
list_sum=150 reversed='CC-MI23VR'

gmos:/$ echo 'int main(){ printf("ans=%d\n", 6*7); return 42; }' > /inline.c
gmos:/$ cc /inline.c -o /inline ; /inline ; echo RC=$?
ans=42
RC=42
```

关机后还可以在宿主机用 `debugfs` 导出 GMOS 内部生成的 `/hello`，用 `llvm-readelf -h -l` 检验其 ELF32 结构完全符合规范，并用 `/sbin/e2fsck -fn target/fs.img` 确认文件系统 100% 干净无误！

---

## EL04.8 任务列表

- [ ] **Exercise EL4.1**（`user/cc/rv32_emit.h` & `user/cc/elf_out.h`，`1/3`~`3/3`）：补全 `split_hi_lo`、`emit_jz` / `patch_jmp` 与双段页对齐 `Elf32_Phdr`
- [ ] **Exercise EL4.2**（`user/cc.c`）：在 `next_tok()` 中实现基于 `SrcFrame` 输入栈的 `#define` 宏透明展开
- [ ] **Exercise EL4.3**（`user/cc.c`，`1/2`~`2/2`）：实现 `to_rval` 左值/右值转换与 `emit_add_sub_values` 指针步长算术
- [ ] **Exercise EL4.4**（`user/cc.c`）：实现单遍三跳转 `for` 循环代码生成
- [ ] **Exercise EL4.5**（`user/cc.c`，`1/2`~`2/2`）：实现变参友好的参数寄存器递增栈保存与函数/数据重定位回填，通过 `testcc` 验收

## EL04.9 实验思考

- **Thinking EL4.1**：`PT_LOAD` 段页对齐与 `spawn_mapper` 按页分配行为的关系
- **Thinking EL4.2**：`.bss` 段零文件体积与 `elf_load_seg` 运行时清零机制追踪
