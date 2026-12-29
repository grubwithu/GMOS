# GMOS Extra Lab 实验指导书

本系列文档参考北航《MOS 操作系统实验指导书》的增量式体例编写，面向完成 Lab1~Lab6 之后的进阶探索（**EL01 ~ EL05**），用于按指导书自己“古法编程”逐步实现各项现代操作系统特性。

## 使用方法

1. **`master` 分支** 保持在完整的 Lab6 基线状态，仅收录本套实验指导书与设计文档，你可以直接基于 `master` 开出自己的开发分支（如 `git checkout -b my-el01`）跟着指导书动手写代码。
2. **`feat/el-01` ~ `feat/el-05` 分支** 保存对应 Extra Lab 的完整可运行参考答案：
   - 卡壳时可随时对照单个文件：`git show feat/el-01:kern/sched.c`
   - 完成后可整体比对差异：`git diff master..feat/el-01`
3. 每个实验都按 MOS 指导书习惯分为 **原理讲解 → `Exercise` 动手任务 → `Thinking` 思考题 → 实验正确结果**，每完成一个阶段都可以在 QEMU 中独立编译运行验收。

## 实验目录

| 编号 | 实验名称 | 实验指导书 | 架构设计 | 参考答案分支 | 状态 |
| :--- | :--- | :--- | :--- | :--- | :--- |
| **EL01** | 多核调度支持（SMP） | [el01-smp.md](el01-smp.md) | [../01-smp.md](../01-smp.md) | `feat/el-01` | ✅ 已完成 |
| **EL02** | 更现代化的 Shell 与用户态基础设施 | [el02-shell.md](el02-shell.md) | [../02-shell.md](../02-shell.md) | `feat/el-02` | ✅ 已完成 |
| **EL03** | 纯 C ext4 文件系统 | [el03-ext4.md](el03-ext4.md) | [../03-ext4.md](../03-ext4.md) | `feat/el-03` | ✅ 已完成 |
| **EL04** | 极简教学级 RV32 `cc` 编译器 | [el04-cc.md](el04-cc.md) | [../04-cc.md](../04-cc.md) | `feat/el-04` | ✅ 已完成 |
| **EL05** | 微内核最小网络栈（VirtIO-Net + TCP/IP） | [el05-net.md](el05-net.md) | [../05-net.md](../05-net.md) | `feat/el-05` | ✅ 已完成 |
