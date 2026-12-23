[PROMPT]
任务：在 `lab6` 分支上修改 `code/kern/schedule/default_sched.c`，实现 Lab6 功能模块二“Round Robin（时间片轮转）调度算法”，补全 `RR_init`、`RR_enqueue`、`RR_dequeue`、`RR_pick_next`、`RR_proc_tick` 五个静态函数，并定义 `default_sched_class` 接入通用调度框架。
操作要求：直接修改 `code/kern/schedule/default_sched.c`，保留 `lab6 function2` 标记并将 `YOUR CODE` 替换为学号 `2412303`。实现保持精简、清晰，不得改动模块一（`proc.c`、`trap.c`）或模块三（`default_sched_stride.c`）的待实现区域。
输出要求：严格依据下面 `[RELY]`、`[GUARANTEE]`、`[SPECIFICATION]` 及工程真实代码完成实现，并在 WSL 环境下使用 RISC-V 工具链编译检查无警告、无报错。

[RELY]
- `code/kern/schedule/sched.h` 定义了 `MAX_TIME_SLICE (5)`、`struct sched_class`（含 `name`、`init`、`enqueue`、`dequeue`、`pick_next`、`proc_tick`）与 `struct run_queue`（含 `run_list`、`proc_num`、`max_time_slice`、`lab6_run_pool`）。
- `code/kern/schedule/default_sched.h` 声明了 `extern struct sched_class default_sched_class;`。
- `code/kern/process/proc.h` 在 `struct proc_struct` 中提供了调度字段：`rq`、`run_link`、`time_slice`、`need_resched`，以及宏 `le2proc(le, member)`。
- `code/libs/list.h` 提供了双向循环链表操作：`list_init`、`list_add_before`、`list_del_init`、`list_next`、`list_empty`。
- `code/kern/schedule/sched.c` 的 `sched_init()` 设置 `sched_class = &default_sched_class` 并调用 `sched_class->init(rq)`；`schedule()` 在 `pick_next` 返回非空后紧接着调用 `dequeue`；`sched_class_proc_tick()` 已对 `idleproc` 单独处理。
- `code/tools/test_lab6.c` 的 `test_lab6_rr_scheduler()` 会清零 `test_rq` 后直接调用 `default_sched_class.init(&test_rq)`，并断言 `strcmp(default_sched_class.name, "RR_scheduler") == 0`、`test_rq.proc_num == 0`、`test_rq.max_time_slice == MAX_TIME_SLICE`，随后依次验证 `enqueue`、`pick_next`、`proc_tick` 与 `dequeue`。

[GUARANTEE]
必须在 `code/kern/schedule/default_sched.c` 中实现以下接口并保持签名不变：
```c
static void RR_init(struct run_queue *rq);
static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc);
static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc);
static struct proc_struct *RR_pick_next(struct run_queue *rq);
static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc);
struct sched_class default_sched_class;
```
- `default_sched_class.name` 必须为 `"RR_scheduler"`，五个函数指针均正确绑定。
- 队列操作严格维护 `run_list`、`run_link`、`proc->rq`、`rq->proc_num` 与 `time_slice` 一致性，满足 `test_lab6_rr_scheduler()` 全部断言且与通用调度框架无缝衔接。

[SPECIFICATION]
1. `RR_init(rq)`：
   - 调用 `list_init(&(rq->run_list))`，将 `rq->proc_num` 置为 `0`，并将 `rq->max_time_slice` 设为 `MAX_TIME_SLICE`（保证独立单元测试直接传清零 `run_queue` 时也初始化有效时间片上限）。
2. `RR_enqueue(rq, proc)`：
   - 断言 `list_empty(&(proc->run_link))` 防止重复入队；
   - 使用 `list_add_before(&(rq->run_list), &(proc->run_link))` 将进程尾插到就绪队列尾部（FIFO 轮转）；
   - 若 `proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice`，将 `proc->time_slice` 重置为 `rq->max_time_slice`；
   - 设置 `proc->rq = rq` 并递增 `rq->proc_num`。
3. `RR_dequeue(rq, proc)`：
   - 断言 `!list_empty(&(proc->run_link)) && proc->rq == rq`；
   - 调用 `list_del_init(&(proc->run_link))` 将节点从队列摘除并重置为空节点，递减 `rq->proc_num`。
4. `RR_pick_next(rq)`：
   - 取 `le = list_next(&(rq->run_list))`；若 `le != &(rq->run_list)` 则返回 `le2proc(le, run_link)`（不负责出队，由调用方 `schedule()` 随后出队），空队列返回 `NULL`。
5. `RR_proc_tick(rq, proc)`：
   - 若 `proc->time_slice > 0`，递减 `proc->time_slice`；
   - 若 `proc->time_slice <= 0`，将 `proc->need_resched` 置为 `1`。
6. `default_sched_class`：
   - 绑定 `.name = "RR_scheduler"` 及上述 5 个函数指针。
