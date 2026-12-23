[PROMPT]
任务：在 `lab6` 分支上实现 Lab6 功能模块三“Stride Scheduling 调度算法”。用斜堆管理可运行进程，每次选择当前 stride 最小的进程，按其优先级更新 stride，使持续占用 CPU 的进程长期获得的时间片数大致与优先级成正比。
目标位置：`code/kern/schedule/default_sched_stride.c` 中标有 `//lab6 function3 YOUR CODE` 的位置，以及 `code/kern/schedule/sched.c` 中 `sched_init()` 选择调度类的分支。
操作要求：直接修改上述两个文件，保留 `lab6 function3` 标记，将 `YOUR CODE` 替换为学号 `2413625`。将默认调度类由 RR 切换为 Stride，保留模块一、RR 及 Challenge 1 的实现，不修改头文件、Makefile、评分脚本或用户程序。
输出要求：依据下面的 [RELY]、[GUARANTEE]、[SPECIFICATION] 和工程真实代码完成实现。简要说明 stride 的回绕比较、选择与出队的分工、优先级与 CPU 时间分配的关系，并给出在 WSL 下使用 RISC-V 工具链和 QEMU 实际执行的命令、结果及未验证项。

[RELY]
- `code/kern/schedule/sched.h` 定义了 `struct sched_class`、`MAX_TIME_SLICE`（5）和 `struct run_queue`。队列的 `lab6_run_pool` 是斜堆根指针，`proc_num` 是在队进程数，`max_time_slice` 是时间片上限。
- `code/kern/process/proc.h` 中每个进程内嵌一个 `skew_heap_entry_t lab6_run_pool` 节点，可用 `le2proc(node, lab6_run_pool)` 取得所属进程。`lab6_stride` 和 `lab6_priority` 均为 `uint32_t`。`alloc_proc()` 会清零进程结构，`lab6_set_priority()` 将传入的零优先级按 1 处理。
- `code/libs/skew_heap.h` 提供 `skew_heap_init`、`skew_heap_insert` 和 `skew_heap_remove`。插入和删除都返回操作后的堆根。合并时仅当 `comp(a, b) == -1` 才优先选择 a。删除后原节点的链接不会自动清空。
- `code/kern/schedule/default_sched.h` 已声明 `extern struct sched_class stride_sched_class;`。`sched.c` 中的 `schedule()` 将仍可运行的当前进程重新入队，选中下一进程后立即调用 `dequeue`，空队列时回退到 `idleproc`。空闲进程的节拍由 `sched_class_proc_tick()` 单独处理。
- `code/tools/test_lab6.c` 中的 `test_lab6_stride_scheduler()` 直接对清零的运行队列调用 `init`，再将 stride 分别为 0 和 100 的两个模拟进程入队。`code/user/priority.c` 用优先级为 1 至 5 的五个子进程统计相同负载下的循环次数 `acc`。

[GUARANTEE]
在 `code/kern/schedule/default_sched_stride.c` 中实现以下六个静态函数并定义调度类：
```c
static int proc_stride_comp_f(void *a, void *b);
static void stride_init(struct run_queue *rq);
static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *stride_pick_next(struct run_queue *rq);
static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc);
struct sched_class stride_sched_class;
```
在 `code/kern/schedule/sched.c` 中更新以下函数，保持签名不变：
```c
void sched_init(void);
```
`stride_sched_class.name` 必须为 `"stride_scheduler"`，将 `init`、`enqueue`、`dequeue`、`pick_next` 和 `proc_tick` 分别绑定到对应的 `stride_*` 函数。允许在 Stride 实现文件内定义 `BIG_STRIDE` 和必要的静态辅助函数，保持公开接口不变。

[SPECIFICATION]
1. `proc_stride_comp_f(a, b)`
   - 前置：a、b 指向两个进程内嵌的斜堆节点。按实验指导书的假设，两个进程的实际累计 stride 之差的绝对值小于 2^31。
   - 达成效果：按所属进程的 stride 排序，a 较小、相等、较大时分别返回 -1、0、1。比较过程不修改进程或队列。
   - 回绕情况：将 `BIG_STRIDE` 取为 `0x7FFFFFFFU`，按 32 位无符号差值的有符号含义判断先后，避免有符号减法溢出。例如 `0xFFFFFFFE` 应排在刚回绕的 `0x00000002` 之前。
2. `stride_init(rq)`
   - 前置：rq 指向待初始化的运行队列，允许传入全零结构。
   - 达成效果：`run_list` 为空循环链表，`lab6_run_pool == NULL`，`proc_num == 0`，`max_time_slice == MAX_TIME_SLICE`。
3. `stride_enqueue(rq, proc)`
   - 前置：rq 已初始化，proc 尚未入队。不得重复插入同一节点。
   - 达成效果：斜堆中新增该进程，堆根指向当前 stride 最小的节点，`proc->rq == rq`，`proc_num` 加 1。保留已有的 stride 和优先级，进程重新入队时不能丢失累计值。
   - 时间片：若剩余时间片在 `[1, rq->max_time_slice]` 内则保留，否则重置为上限。
4. `stride_dequeue(rq, proc)`
   - 前置：proc 属于 rq，且其斜堆节点仍在队中。
   - 达成效果：移除指定节点并更新堆根，`proc_num` 减 1，清空 `proc->rq` 和该节点的链接，使其可以再次入队。保留进程的 stride、优先级和剩余时间片。
   - 边界情况：既能删除刚选中的堆根，也能删除非根节点。移除最后一个节点后堆根为 `NULL`，计数为 0。
5. `stride_pick_next(rq)`
   - 前置：rq 已初始化，非空时堆根对应当前 stride 最小的进程。
   - 情况一（空队列）：返回 `NULL`，队列状态不变。
   - 情况二（非空队列）：返回堆根所属进程，仅将该进程的 `lab6_stride` 按 32 位无符号运算增加一个步长。正优先级的步长为 `BIG_STRIDE / lab6_priority`，优先级为 0 时按 1 计算，整数除法结果为 0 时步长取 1。
   - 达成效果：每次选中只累计一次步长。由 `schedule()` 紧接着移除选中的节点，本函数不出队、不改变堆的链接、队列归属或计数。
6. `stride_proc_tick(rq, proc)`
   - 前置：proc 为本次接收时钟节拍的非空闲进程。
   - 达成效果：正的剩余时间片每次减少 1，耗尽或原本为 0 时置 `need_resched = 1`。仍有剩余时保留已有的调度请求。节拍处理不累加 stride，不直接调用 `schedule()`。
7. `sched_init()`
   - 前置：现有 `SCHED_USE_FIFO` 和 `SCHED_USE_SJF` 分支分别选择 FIFO 和 SJF，`#else` 分支选择 RR。
   - 达成效果：在 `#else` 分支中注释掉原有的 `sched_class = &default_sched_class;`，改用 `sched_class = &stride_sched_class;`，使默认构建直接运行 Stride。保留 FIFO 和 SJF 分支、运行队列初始化和调度类名称输出逻辑。

验证要求：
- 在 `code/` 下运行 `make grade`，核对 `[Test RR Scheduler] PASS` 和 `[Test Stride Scheduler] PASS`。确认两个模拟进程中先选中 PID 101，选中后其 stride 增加，时间片从 1 减到 0 时触发重新调度，依次出队后堆为空。
- 补充检查空队列、相等及跨回绕的 stride、零优先级、非根节点删除、带剩余时间片重新入队等情况。说明各项检查方式和结果。
- 执行 `make clean && make build-priority && make qemu`，确认未指定调度算法时启动日志包含 `sched class: stride_scheduler` 且运行的是 `priority`。按优先级列出五个子进程的 `acc`，用各自的计数除以优先级为 1 的进程计数，观察比例是否接近 1∶2∶3∶4∶5，允许计时和取整误差。
