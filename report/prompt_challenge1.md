[PROMPT]
任务：在 `lab6` 分支上实现扩展练习 Challenge 1（其他基本调度算法）的最精简版本：基于现有 `struct sched_class` 框架新增 **FIFO（先来先服务）** 与 **SJF（短作业优先）** 两种经典非抢占式调度类，提供编译期宏切换机制，并编写用户态定量对比测试程序 `code/user/schedbench.c`。
操作要求：保持改动极简、零冲突：
- 在新建文件 `code/kern/schedule/challenge_sched.c` 中实现 `fifo_sched_class` 与 `sjf_sched_class`（标注 `//lab6 challenge1 2412303`）；
- 在 `code/kern/schedule/default_sched.h` 中补充二者的 `extern` 声明；
- 在 `code/kern/schedule/sched.c` 的 `sched_init()` 中用 `#if defined(SCHED_USE_FIFO)` / `#elif defined(SCHED_USE_SJF)` 支持编译期切换，默认分支仍保持 `default_sched_class` 不影响常规评测；
- 在新建文件 `code/user/schedbench.c` 中实现包含不同 CPU 突发长度的多进程对比测试；
- 不得修改 `proc.h`、`sched.h`、`proc.c`、`trap.c`、`syscall.c`、`default_sched_stride.c` 或 `Makefile`。

[RELY]
- `code/Makefile` 已自动扫描 `kern/schedule/*.c` 与 `user/*.c` 参与构建，并将外部传入的 `$(DEFS)` 拼入 `CFLAGS`，因此无需修改 `Makefile` 即可通过 `DEFS=-DSCHED_USE_FIFO` 或 `DEFS=-DSCHED_USE_SJF` 切换调度类、通过 `build-schedbench` 运行对比用例。
- `code/kern/schedule/sched.h` 与 `code/libs/list.h` 提供 `struct sched_class`、`struct run_queue`、`MAX_TIME_SLICE` 与双向链表操作。
- `code/kern/process/proc.h` 的 `struct proc_struct` 已包含 `lab6_priority` 字段，`code/user/libs/ulib.h` 已提供 `lab6_setpriority(uint32_t)`、`gettime_msec()`、`fork()`、`yield()`、`waitpid()` 与 `exit()`，无需新增系统调用。

[GUARANTEE]
1. 新增 `code/kern/schedule/challenge_sched.c`，导出 `fifo_sched_class`（`.name = "FIFO_scheduler"`）与 `sjf_sched_class`（`.name = "SJF_scheduler"`），完整实现 `init`、`enqueue`、`dequeue`、`pick_next`、`proc_tick` 五个接口。
2. 更新 `code/kern/schedule/default_sched.h` 与 `code/kern/schedule/sched.c`，保证默认构建行为不变，且 `DEFS=-DSCHED_USE_FIFO`、`DEFS=-DSCHED_USE_SJF` 与默认构建均能无警告编译链接。
3. 新增 `code/user/schedbench.c`，能够分别在 RR、FIFO、SJF（及后续 Stride）下运行并输出每个作业的响应时间 `resp`、周转时间 `turn` 与平均周转时间 `avg_turn`，用于定量分析护航效应与适用场景。

[SPECIFICATION]
1. **FIFO 调度类（`fifo_sched_class`）**：
   - `FIFO_init`：初始化 `rq->run_list`，`rq->proc_num = 0`，`rq->max_time_slice = MAX_TIME_SLICE`；
   - `FIFO_enqueue`：断言 `list_empty(&proc->run_link)`，尾插至 `rq->run_list`，更新 `proc->rq = rq` 与 `rq->proc_num++`；
   - `FIFO_dequeue`：断言 `!list_empty(&proc->run_link) && proc->rq == rq`，调用 `list_del_init` 并 `rq->proc_num--`；
   - `FIFO_pick_next`：返回队首进程，空队列返回 `NULL`；
   - `FIFO_proc_tick`：非抢占式，时钟节拍不置位 `need_resched`（进程运行至退出、阻塞或主动 `yield`）。
2. **SJF 调度类（`sjf_sched_class`）**：
   - 复用 `proc->lab6_priority` 表示预计作业长度（数值越小作业越短）；
   - `SJF_init` / `SJF_enqueue` / `SJF_dequeue` / `SJF_proc_tick` 与 FIFO 一致（非抢占式）；
   - `SJF_pick_next`：空队列返回 `NULL`；非空时遍历 `rq->run_list`，选取 `lab6_priority` 最小的进程（相同长度按队中先后顺序 FIFO 打破平局）。
3. **编译期切换（`sched.c` `sched_init()`）**：
   - 定义 `SCHED_USE_FIFO` 时选用 `&fifo_sched_class`；
   - 定义 `SCHED_USE_SJF` 时选用 `&sjf_sched_class`；
   - 否则保持默认 `&default_sched_class`。
4. **用户态定量测试（`code/user/schedbench.c`）**：
   - 创建 4 个不同突发长度的子进程 `{80, 10, 40, 20}`（长作业先到达，便于复现 FIFO 护航效应）；
   - 子进程启动后先调用 `lab6_setpriority(job_bursts[i])` 注册预计长度并 `yield()` 一次，确保所有作业全部就绪注册后再进入计时执行；
   - 执行按 `job_bursts[i]` 成比例的 CPU 负载后，打印各作业的 `resp`、`turn`，父进程 `waitpid` 汇总打印 `avg_turn`。
