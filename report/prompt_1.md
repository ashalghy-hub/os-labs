你是一名熟悉 uCore、RISC-V 特权架构、中断处理和操作系统进程调度的内核开发工程师。

请基于当前项目源码，完成 uCore Lab 6 中 `kern/trap/trap.c` 的时钟中断处理更新。

**目标位置：**

`//lab6 function1-2 YOUR CODE update interrupt_handler`

**任务要求：**

1. 首先阅读 `kern/trap/trap.c` 中的 `interrupt_handler(struct trapframe *tf)`，理解现有 `IRQ_S_TIMER` 分支的处理逻辑。
2. 检查项目中已有的定时器接口、时钟计数变量以及 `sched_class_proc_tick(struct proc_struct *)` 的声明和实现。
3. 保留 Lab 3 已实现的时钟中断处理逻辑，包括：
   - 设置下一次时钟中断事件，保证定时器持续工作。
   - 更新系统时钟计数。
   - 保留项目已有的其他时钟相关处理。
4. 在 `IRQ_S_TIMER` 分支中增加 Lab 6 的调度节拍处理：
   - 检查当前进程指针 `current` 是否有效。
   - 当 `current != NULL` 时，调用 `sched_class_proc_tick(current)`。
   - 通过调度类接口更新当前进程的时间片，并在需要时设置 `need_resched`。
5. 将具体调度策略交给调度类实现，确保时钟中断处理逻辑同时适用于 RR 和 Stride 调度。

**实现约束：**

- 不删除、不改写其他中断原因的处理逻辑。
- 不在中断处理函数中直接实现 RR 或 Stride 算法。
- 不直接操作 `current->time_slice` 或 `current->need_resched` 来替代调度类接口。
- 不直接调用 `schedule()` 替代 `sched_class_proc_tick()`。
- 保持下一次时钟事件的设置逻辑，避免定时器只触发一次。
- 根据项目现有代码确定计时器 API 和时钟计数变量，不编造不存在的函数或常量。
- 遵循原有代码风格，避免不必要的代码重构。

**验证要求：**

完成后检查：

1. 每次时钟中断都能正确设置下一次时钟事件。
2. 时钟计数仍按原有逻辑更新。
3. `current` 非空时，调度类节拍接口能够被调用。
4. `current` 为空时不会发生非法指针访问。
5. 不影响其他中断分支的正常处理。
6. 中断处理代码不包含对某种具体调度算法的硬编码。

**输出要求：**

1. 直接修改 `kern/trap/trap.c` 中对应位置。
2. 展示修改后的关键代码或 diff。
3. 简要说明从时钟中断到 `sched_class_proc_tick()`，再到 `need_resched` 的调用关系。
4. 如可以执行构建，运行项目现有编译命令并报告结果。

仅完成本任务，不修改无关文件或重新实现调度器。
