# GMOS Extra Lab 实验指导书

本系列文档完全参照北航《MOS 操作系统实验指导书》（`docs/guide-book.pdf`）的**挖空填空 + 增量 `git merge`** 体例设计，面向完成 Lab1~Lab6 之后的进阶探索（**EL01 ~ EL05**），让你找回原汁原味“对着指导书古法编程、逐关填空白、跑通测试再合入下一关”的纯粹乐趣。

---

## 分支体系说明

仓库共维护三组职责分明的分支：

1. **`el-01` → `el-02` → `el-03` → `el-04` → `el-05`（挖空填空实验起始分支链，推荐使用）**
   - 每个 `el-0N` 分支在上一关基础上提供本实验所需的头文件、数据结构声明、构建配置、外围工具与自动化测试程序（如 `testsmp`、`testmalloc`、`testext4`、`testcc`、`testnet`），并将 **5~7 组最核心的机制与算法代码挖空**（标记为 `Exercise ELN.x: Your code here.`），同时保留可编译占位桩，签出即可直接 `make all` 编译通过。
   - 严格保证后续分支不会触碰前序分支的挖空区域——因此你自己在前序实验中手写的全部代码，在 `git merge` 下一关时将**零冲突完整保留**！
2. **`feat/el-01` ~ `feat/el-05`（完整标准答案分支）**
   - 保存每个 Extra Lab 100% 填满并通过多核 QEMU 与 `e2fsck` 验收的参考实现。
   - 卡壳或验收时可精确查看当前关的标准答案填空对比：
     ```bash
     git diff el-01..feat/el-01          # 查看 EL01 所有挖空处的标准答案
     git show feat/el-03:fs/ext4.c       # 查看单个文件的标准答案实现
     ```
3. **`master`（纯净 Lab6 基线 + 全套文档）**
   - 保持在原汁原味的单核 Lab6 代码基线，如果你想挑战“不看脚手架、完全从零手写架构”，也可以直接从 `master` 出发。

---

## 标准闯关流程（与北航 MOS 完全一致）

```bash
# 1. 基于第一关挖空分支 el-01 创建你自己的实验开发分支（例如 my-gmos）
git checkout -b my-gmos el-01

# 2. 搜索当前实验的所有挖空位置，阅读 el01-smp.md 依次完成填空
grep -rn "Exercise EL1" sbi init include kern user

# 3. 编译并在 4 核 QEMU 中运行 testsmp 验收通过后，提交你的实现
make clean && make all
make run SMP=4
git add -u && git commit -m "complete EL01 SMP exercises"

# 4. 增量合并下一关挖空分支（你的手写代码自动保留，零冲突引入下一关脚手架与新考题！）
git merge el-02
grep -rn "Exercise EL2" kern user
# ... 完成 EL02 并 commit ...

git merge el-03   # 进入 EL03 ext4 文件系统
git merge el-04   # 进入 EL04 原生 RV32IM cc 编译器
git merge el-05   # 进入 EL05 微内核 VirtIO-Net + TCP/IP 网络栈
```

---

## 实验目录与挖空统计

| 编号 | 实验名称 | 实验指导书 | 架构设计 | 挖空起始分支 | 标准答案分支 | 核心填空题 |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **EL01** | 多核调度支持（SMP） | [el01-smp.md](el01-smp.md) | [../01-smp.md](../01-smp.md) | `el-01` | `feat/el-01` | `Exercise EL1.1` ~ `EL1.7`（共 17 空） |
| **EL02** | 更现代化的 Shell 与用户态基础设施 | [el02-shell.md](el02-shell.md) | [../02-shell.md](../02-shell.md) | `el-02` | `feat/el-02` | `Exercise EL2.1` ~ `EL2.5`（共 10 空） |
| **EL03** | 纯 C ext4 文件系统 | [el03-ext4.md](el03-ext4.md) | [../03-ext4.md](../03-ext4.md) | `el-03` | `feat/el-03` | `Exercise EL3.1` ~ `EL3.5`（共 9 空） |
| **EL04** | 极简教学级 RV32 `cc` 编译器 | [el04-cc.md](el04-cc.md) | [../04-cc.md](../04-cc.md) | `el-04` | `feat/el-04` | `Exercise EL4.1` ~ `EL4.5`（共 10 空） |
| **EL05** | 微内核最小网络栈（VirtIO-Net + TCP/IP） | [el05-net.md](el05-net.md) | [../05-net.md](../05-net.md) | `el-05` | `feat/el-05` | `Exercise EL5.1` ~ `EL5.6`（共 12 空） |
