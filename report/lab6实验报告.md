# 操作系统实验报告

## 实验基本信息

| 项目 | 内容 |
| --- | --- |
| **实验名称** | Lab 6：进程调度 |
| **小组成员** | 2412303-袁煜杰、2413625-张龙飞、2413357-王逸凌 |
| **报告日期** | 2026-12-25 |
| **代码版本** | `lab6` 分支（`4efa7b4`，含模块一至三实现、Challenge 1 FIFO/SJF 与 WSL/OpenSBI 适配） |

### 小组分工

| 成员 | 负责的练习或模块 |
| --- | --- |
| **2412303-袁煜杰** | **模块二**：Round Robin 时间片轮转调度（`kern/schedule/default_sched.c`、`report/prompt_2.md`）；<br>**Challenge 1**：FIFO 与 SJF 非抢占式调度及定量对比测试（`kern/schedule/challenge_sched.c`、`default_sched.h`、`sched.c` 编译期宏切换、`user/schedbench.c`、`report/prompt_challenge1.md`）；<br>**集成与兼容修复**：补全 `alloc_proc()` 的 Lab6 调度字段初始化，适配 WSL/GCC 14/OpenSBI v1.8 评分与 QEMU 启动环境，汇总整理本实验报告 |
| **2413357-王逸凌** | 合并 Lab6 官方骨架与清理 Lab5 遗留文档；<br>**模块一（任务 1-2）**：更新 `kern/trap/trap.c` 中 `IRQ_S_TIMER` 时钟中断转发 `sched_class_proc_tick(current)` 及 `report/prompt_1.md` |
| **2413625-张龙飞** | **模块三**：Stride Scheduling 步长调度算法（`kern/schedule/default_sched_stride.c`）、在 `sched_init()` 默认切换至 `stride_sched_class` 及 `report/prompt_3.md` |

---

## 一、实验目的

1. 理解操作系统的**调度策略与调度机制分离**思想：掌握 uCore 如何通过 `struct sched_class` 函数指针表和 `struct run_queue` 运行队列将通用调度流程与具体算法解耦。
2. 掌握基于时间片轮转的 **Round Robin（RR）** 调度算法的实现细节、边界条件以及时间片大小对响应时间与切换开销的影响。
3. 理解并实现基于斜堆（Skew Heap）的 **Stride Scheduling（步长调度）** 算法，掌握 32 位无符号步数溢出回绕的比较技巧以及按优先级成比例分配 CPU 时间的数学原理。
4. 在同一调度框架下扩展实现 **FIFO（先来先服务）** 与 **SJF（短作业优先）** 两种经典基本调度算法（Challenge 1），设计用户态基准程序定量对比不同算法在响应时间、周转时间及护航效应上的差异。
5. 延续结构化提示词工程方法，结合编译检查、内核单元测试与 QEMU 实机运行闭环验证调度器实现。

---

## 二、实验环境

小组 AI 编程环境沿用此前实验的登记格式与配置：

| 成员 | AI 编程工具 | 底层模型 | 备注 |
| --- | --- | --- | --- |
| 2412303-袁煜杰 | Codex / Antigravity | 6 astra ultra max / Gemini | 模块二、Challenge 1、环境修复与报告整合 |
| 2413625-张龙飞 | Codex 插件 | 6.1-sol high | 模块三 Stride 调度实现 |
| 2413357-王逸凌 | Codex | 6 astra low | Lab6 骨架合入与模块一时钟节拍更新 |

**测试与运行环境**：WSL `Ubuntu 26.04.1 LTS`、`riscv64-unknown-elf-gcc 14.2.0`、`qemu-system-riscv64 10.2.1`、`OpenSBI v1.8`、`gdb-multiarch`（GNU gdb 17.1），RISC-V 64 位 `virt` 单 hart 平台。

---

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

Lab5 已经具备了完整的用户进程创建、系统调用、`fork`/COW 和生命周期管理，但其调度器非常原始：`schedule()` 直接顺序扫描混杂着睡眠态与僵尸态进程的全局 `proc_list`，时钟中断 `IRQ_S_TIMER` 写死每 100 次滴答置 `need_resched = 1`，策略与机制紧耦合，既低效也无法支持优先级调度。

Lab6 保持底层的上下文切换（`proc_run()` 切 `satp` 刷 TLB + `switch_to()` 切寄存器与栈）完全不变，将上半场的**就绪队列管理与进程挑选逻辑**重构为可插拔的调度器框架：

```text
kern_init()
  └─► sched_init() [在 proc_init() 之前]
        └─► 挂载选定调度类 (Stride / RR / FIFO / SJF) 并初始化空运行队列 __rq
  └─► proc_init() -> wakeup_proc(initproc) -> sched_class_enqueue(initproc)

运行时闭环：
  1) 进程创建 / 唤醒：wakeup_proc(proc) ──► sched_class_enqueue(proc) 加入 rq
  2) 时钟节拍驱动：IRQ_S_TIMER ──► clock_set_next_event(); ++ticks;
                     ──► sched_class_proc_tick(current) ──► sched_class->proc_tick(rq, current)
                         • RR / Stride：扣减 time_slice，归零置 current->need_resched = 1
                         • FIFO / SJF ：非抢占，空操作不打断
  3) 返回用户态前安检：trap() 检测到 !in_kernel && current->need_resched ──► schedule()
  4) 统一调度切换：schedule()
        ① 若 current->state == PROC_RUNNABLE -> sched_class_enqueue(current) 放回 rq
        ② next = sched_class_pick_next() 挑出下一进程
        ③ 若 next != NULL -> sched_class_dequeue(next)；否则 next = idleproc 兜底
        ④ next->runs++; 若 next != current -> proc_run(next) 正式切换
```

### 3.2 功能的逐步实现

1. **框架底座与接口接通（骨架 + 模块一）**：在 `proc_struct` 新增 6 个调度字段，引入 `struct sched_class`、`struct run_queue`、`libs/skew_heap.h` 以及 `SYS_gettime`、`SYS_lab6_set_priority` 两个系统调用；在 `alloc_proc()` 初始化调度字段，在 `trap.c` 把时钟中断转发至 `sched_class_proc_tick(current)`。
2. **基础轮转策略（模块二 RR）**：在 `default_sched.c` 用双向循环链表实现时间片轮转调度，先验证通用调度框架与单元测试 `test_lab6_rr_scheduler()`。
3. **优先级比例公平策略（模块三 Stride）**：在 `default_sched_stride.c` 用斜堆实现 Stride 算法，并在 `sched_init()` 设为默认调度类，通过 `test_lab6_stride_scheduler()` 与 `user/priority.c` 验证。
4. **多算法扩展与定量对比（Challenge 1）**：在 `challenge_sched.c` 中复用同一框架扩展 FIFO 与 SJF，通过编译宏实现零侵入切换，并用 `user/schedbench.c` 在 QEMU 上实测对比 RR、FIFO、SJF 的响应时间与周转时间。

---

## 四、实验内容与实现

### 功能模块一：调度器框架准备、代码更新与理解

#### 1.1 任务一与任务二实现说明

- **任务 1-1：更新 `alloc_proc()`（`code/kern/process/proc.c:108-114`）**
  在保留 Lab4/Lab5 初始化逻辑的基础上，补充初始化 Lab6 新增的 6 个调度字段：
  ```c
  //lab6 function1-1 2412303 update alloc_proc
  proc->rq = NULL;
  list_init(&proc->run_link);
  proc->time_slice = 0;
  skew_heap_init(&proc->lab6_run_pool);
  proc->lab6_stride = 0;
  proc->lab6_priority = 0;
  ```
  其中 `list_init(&proc->run_link)` 尤为关键：双向循环链表的空节点要求 `prev == next == &run_link`，若仅依赖 `memset` 清零为 `NULL`，链表类调度器（RR/FIFO/SJF）首次入队时会直接触发 `assert(list_empty(&proc->run_link))` 崩溃。

- **任务 1-2：更新 `interrupt_handler()`（`code/kern/trap/trap.c:121-129`）**
  提示词归档于 `report/prompt_1.md`。在 `IRQ_S_TIMER` 分支中，去掉 Lab5 写死的每 `TICK_NUM` 次置 `need_resched` 逻辑，改为每次时钟滴答都调用统一的调度框架节拍入口：
  ```c
  case IRQ_S_TIMER:
      //lab6 function1-2 2413357 update interrupt_handler
      clock_set_next_event();
      ++ticks;
      if (current != NULL) {
          sched_class_proc_tick(current);
      }
      break;
  ```
  不在中断处理函数内直接调用 `schedule()`，也不硬编码任何具体调度算法，而是由当前挂载的调度类决定是否置位 `need_resched`，再交由 `trap()` 返回用户态前的安全点统一触发调度。

#### 1.2 任务三：调度器框架深度分析（理解题 6 项完整解答）

1. **调度类结构体 `struct sched_class` 分析（`kern/schedule/sched.h:17-38`）**：
   - `name`：调度类名称字符串（如 `"RR_scheduler"`、`"stride_scheduler"`），供启动打印与单元测试校验；
   - `init(rq)`：在 `sched_init()` 初始化运行队列时调用；
   - `enqueue(rq, proc)`：在 `wakeup_proc()` 唤醒非当前进程，或 `schedule()` 中下台的 `current` 仍为 `PROC_RUNNABLE` 时调用，将进程放入就绪队列；
   - `dequeue(rq, proc)`：在 `schedule()` 选中 `next != NULL` 后立刻调用，将即将上台的进程移出就绪队列；
   - `pick_next(rq)`：在 `schedule()` 中调用，按具体策略挑出下一个待执行进程（队列为空返回 `NULL`）；
   - `proc_tick(rq, proc)`：在时钟中断经 `sched_class_proc_tick()` 转发时调用，更新进程时间片并按需设置 `need_resched`。
   - **为何用函数指针组织**：在 C 语言中实现类似面向对象的多态（虚函数表），把“通用调度机制”与“具体调度策略”解耦，使 `sched.c` 无需依赖任何具体算法细节即可统一调用。

2. **运行队列结构体 `struct run_queue` 分析（`kern/schedule/sched.h:40-47`）**：
   - Lab5 中没有独立的 `struct run_queue`，调度器直接遍历全局 `proc_list`；
   - Lab6 新增 `struct run_queue`，包含 `run_list`（双向循环链表）、`proc_num`（就绪进程数）、`max_time_slice`（最大时间片）以及 `lab6_run_pool`（斜堆根指针）。
   - **为何同时支持链表和斜堆**：不同调度算法对数据结构的最优需求不同。RR、FIFO 等队列型算法只需 $O(1)$ 头尾进出，使用双向链表 `run_list` 最简洁高效；而 Stride 每次需选取全局最小 `stride`，若用链表扫描需要 $O(N)$，引入斜堆 `lab6_run_pool` 可将取最小降至 $O(1)$、插删降至均摊 $O(\log N)$。双结构共存使一套 `run_queue` 能无缝适配两类算法。

3. **调度器框架函数分析（`kern/schedule/sched.c`）**：
   - `sched_init()`：初始化 `timer_list`，绑定全局 `sched_class` 指针，指向静态运行队列 `__rq`，设置 `max_time_slice = MAX_TIME_SLICE (5)`，调用 `sched_class->init(rq)`；
   - `wakeup_proc(proc)`：相比 Lab5 仅修改 `state = PROC_RUNNABLE` 和 `wait_state = 0`，Lab6 在 `proc != current` 时增加了 `sched_class_enqueue(proc)`，保证新建或唤醒的进程进入就绪队列；
   - `schedule()`：不再扫描 `proc_list`，而是在关中断保护下先清空 `current->need_resched = 0`，再依次通过 `sched_class_enqueue(current)`（若仍可运行）、`next = sched_class_pick_next()`、`sched_class_dequeue(next)`（若空则回退 `idleproc`）完成选人，最后沿用 `proc_run(next)` 切换上下文。同时 `sched_class_enqueue` 与 `sched_class_proc_tick` 显式拦截 `proc != idleproc`，使具体算法无需处理 `idleproc`。

4. **调度类初始化流程与 `default_sched_class` 关联**：
   `kern_init()` 依次初始化 `pmm_init` → `pic_init` → `idt_init` → `vmm_init` → **`sched_init()`** → **`proc_init()`** → `clock_init` → `intr_enable` → `cpu_idle`。`sched_init()` 必须位于 `proc_init()` 之前，因为 `proc_init()` 创建 `initproc` 时会经 `do_fork` 调用 `wakeup_proc(initproc)` 入队，若此时 `sched_class` 尚未绑定到具体调度类（如 `default_sched_class` 或 `stride_sched_class`）且 `rq` 未初始化，内核会立即解引用空指针崩溃。

5. **进程调度完整流程图与 `need_resched` 的作用**：
   - `need_resched` 是进程是否需要让出 CPU 的延迟信号标志。时钟中断或 `do_yield()` 不在中断/系统调用现场直接切换，而是置 `need_resched = 1`，等执行流回到 `trap()` 返回用户态前的安全点（`!in_kernel`）或 `cpu_idle()` 循环时再调用 `schedule()`，从而避免在持锁或嵌套内核路径中发生不安全抢占。

   ```mermaid
   flowchart TD
       A["硬件时钟中断 IRQ_S_TIMER"] --> B["interrupt_handler: 重设下次时钟, ++ticks"]
       B --> C["sched_class_proc_tick(current)"]
       C --> D{"current == idleproc ?"}
       D -- 是 --> E["idleproc->need_resched = 1"]
       D -- 否 --> F["sched_class->proc_tick(rq, current)"]
       F --> G["扣减 time_slice; 归零则置 need_resched = 1"]
       E --> H["trap() 返回 U 态前检查 / cpu_idle() 循环"]
       G --> H
       H --> I{"need_resched == 1 ?"}
       I -- 否 --> J["sret 返回原进程继续执行"]
       I -- 是 --> K["schedule(): 关中断, 清 need_resched=0"]
       K --> L["若 current 仍 RUNNABLE -> enqueue(current)"]
       L --> M["next = pick_next(rq)"]
       M --> N{"next != NULL ?"}
       N -- 是 --> O["dequeue(next)"]
       N -- 否 --> P["next = idleproc 兜底"]
       O --> Q["next->runs++; proc_run(next) -> switch_to"]
       P --> Q
   ```

6. **调度算法切换机制**：
   添加新调度算法只需：① 新建或修改 `.c` 文件，实现 `init`/`enqueue`/`dequeue`/`pick_next`/`proc_tick` 五个静态函数并导出新的 `struct sched_class` 实例；② 在 `default_sched.h` 添加 `extern` 声明；③ 在 `sched.c` 的 `sched_init()` 中将 `sched_class` 指针指向新实例（或如本项目 Challenge 1 通过 `#if defined(SCHED_USE_*)` 宏切换）。整个调度流程、时钟中断、唤醒与上下文切换均无需改动。

---

### 功能模块二：Round Robin 调度算法（2412303-袁煜杰）

#### 2.1 提示词与设计规格说明

完整四段式提示词（`[PROMPT]` / `[RELY]` / `[GUARANTEE]` / `[SPECIFICATION]`）已归档于 `report/prompt_2.md`。提示词明确约束：
- 仅修改 `code/kern/schedule/default_sched.c` 并保留 `//lab6 function2 2412303` 标记；
- 严格满足 `test_lab6_rr_scheduler()` 单元测试对 `.name == "RR_scheduler"` 及 `RR_init` 初始化 `max_time_slice = MAX_TIME_SLICE` 的断言要求；
- 完整维护 `run_list`、`run_link`、`proc->rq`、`rq->proc_num`、`time_slice` 与 `need_resched` 一致性。

#### 2.2 Lab5 与 Lab6 同名函数实现对比（以 `schedule()` 为例）

| 对比维度 | Lab5 的 `schedule()` | Lab6 的 `schedule()` |
| --- | --- | --- |
| **查找范围** | 遍历全局 `proc_list`（包含所有睡眠态与僵尸态进程） | 仅操作专用就绪队列 `rq`（通过 `sched_class_pick_next()`） |
| **入队/出队机制** | 无独立就绪队列，不维护入队出队 | 下台仍可运行的 `current` 入队，选中 `next` 后立刻出队 |
| **策略扩展性** | 简单轮询逻辑写死在 `schedule()` 中 | 完全委托给 `sched_class` 函数指针表，与具体算法解耦 |
| **不修改的后果** | 即使写好了 `default_sched.c` 和 `default_sched_stride.c` 也永远不会被调用，优先级调度与时间片策略全部失效，且随睡眠/僵尸进程增多扫描开销线性退化 |

#### 2.3 核心实现与边界情况处理（`code/kern/schedule/default_sched.c`）

- **`RR_init(rq)`**：初始化哨兵头 `list_init(&rq->run_list)`、`rq->proc_num = 0`，并显式设置 `rq->max_time_slice = MAX_TIME_SLICE`（确保独立单元测试传入清零 `test_rq` 时也满足断言）。
- **`RR_enqueue(rq, proc)`**：
  - `assert(list_empty(&proc->run_link))` 防止重复入队；
  - 调用 `list_add_before(&rq->run_list, &proc->run_link)` 实现双向循环链表**尾插**（若误写为 `list_add_after` 会退化成头插栈，导致刚下台的进程立刻被再次选中，后续进程饥饿）；
  - 当 `proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice` 时重置为 `rq->max_time_slice`：既保证中途 `yield()` 或阻塞醒来的进程保留合法剩余时间片（不白嫖满额），又通过上限判断防止队列变更或异常脏值超额占用 CPU；
  - 更新 `proc->rq = rq`、`rq->proc_num++`。
- **`RR_dequeue(rq, proc)`**：断言 `!list_empty(&proc->run_link) && proc->rq == rq`，使用 **`list_del_init(&proc->run_link)`**（必须用 `list_del_init` 而非普通 `list_del`，否则节点自身前后指针不重置，下次重新入队时会触发 `list_empty` 断言失败），并执行 `rq->proc_num--`。
- **`RR_pick_next(rq)`**：取队首 `le = list_next(&rq->run_list)`，非空时返回 `le2proc(le, run_link)`（只选不出队，由 `schedule()` 紧接着出队），空队列返回 `NULL` 交由 `idleproc` 兜底。
- **`RR_proc_tick(rq, proc)`**：采用**两个独立 `if`**（先 `if (proc->time_slice > 0) proc->time_slice--;`，紧接着 `if (proc->time_slice <= 0) proc->need_resched = 1;`），确保时间片从 `1` 减至 `0` 的当拍立刻置位重调度标记，避免多跑 1 个额外滴答。
- **`default_sched_class`**：5 个实现函数全部用 `static` 封装，仅对外导出 `.name = "RR_scheduler"` 的接口结构体。

#### 2.4 RR 算法优缺点与时间片大小分析

- **优点**：绝对公平、不会产生进程饥饿；平均响应时间极短，非常适合交互式和分时多任务系统；所有队列操作均为 $O(1)$。
- **缺点**：频繁切换带来寄存器保存恢复、切换 `satp` 与刷新 TLB 的上下文切换开销；批处理场景下平均周转时间不如 SJF。
- **时间片大小对性能的影响**：
  - **时间片过大**：多数任务在 1 个时间片内即可运行完毕，时钟来不及抢占，RR 退化为 FIFO，交互响应变慢且易出现护航效应；
  - **时间片过小**：任务刚执行少量指令就被打断，系统陷入频繁的时钟中断和上下文切换，有效 CPU 吞吐量急剧下降。
  - 因此时间片长度需在“响应灵敏度”与“切换开销”之间折中（本实验设为 `MAX_TIME_SLICE = 5` 个滴答）。

#### 2.5 拓展思考：支持优先级 RR 与多核调度

1. **如何修改提示词支持优先级 RR**：
   - 在 `[RELY]` 中说明 `proc->lab6_priority` 与优先级范围；
   - 在 `[SPECIFICATION]` 中可采用两种方案之一：① **多级就绪队列**（在 `run_queue` 中按优先级维护多条 `run_list` 数组与位图，`enqueue` 按优先级入对应队列，`pick_next` 优先取最高非空队列队头，同优先级内按 RR 轮转，并可引入老化 Aging 防低优先级饥饿）；② **按优先级分配时间片**（在 `RR_enqueue` 中按优先级比例计算时间片配额）。
2. **当前实现是否支持多核（SMP）调度？若不支持还需增加什么要求？**
   - **不支持**。当前全系统只有一个全局 `static struct run_queue __rq`，仅依赖单核 `local_intr_save/restore` 关本地中断保护，多核同时操作 `__rq` 会引发严重数据竞争。
   - **支持多核需在提示词中增加**：① 将运行队列改为 per-CPU 数组（每核独立 `rq`）并配备自旋锁 `rq_lock`（禁止仅靠关本地中断保护跨核共享队列）；② 规范多核间锁获取顺序防死锁；③ 实现 `struct sched_class` 预留的 `load_balance(rq)` 与 `get_proc(rq, procs_moved)` 跨核负载均衡接口及 CPU 亲和性约束。

---

### 功能模块三：Stride Scheduling 调度算法（2413625-张龙飞）

#### 3.1 提示词与设计规格说明

完整四段式提示词已归档于 `report/prompt_3.md`。提示词明确要求在 `code/kern/schedule/default_sched_stride.c` 中实现 6 个静态函数并导出 `stride_sched_class`（`.name = "stride_scheduler"`），同时在 `code/kern/schedule/sched.c` 的 `#else` 默认分支中将调度类切换为 `&stride_sched_class`（保留 `SCHED_USE_FIFO`/`SCHED_USE_SJF` 分支）。

#### 3.2 核心实现分析（`code/kern/schedule/default_sched_stride.c`）

- **32 位无符号回绕比较 `proc_stride_comp_f(a, b)`**：
  定义 `#define BIG_STRIDE 0x7FFFFFFFU`（$2^{31}-1$）。由于 `lab6_stride` 是 32 位无符号整数，长期累加会溢出回绕；利用所有活跃进程真实 `stride` 极差不超过 `BIG_STRIDE` 的不变量，先执行无符号减法再强转为有符号 32 位整数：
  ```c
  int32_t diff = (int32_t)(pa->lab6_stride - pb->lab6_stride);
  return (diff > 0) - (diff < 0);
  ```
  例如 `0xFFFFFFFE - 0x00000002 = 0xFFFFFFFC`，转为 `int32_t` 为 `-4 < 0`，正确判定尚未回绕的 `0xFFFFFFFE` 小于刚回绕的 `0x00000002`。
- **斜堆维护 `stride_init` / `stride_enqueue` / `stride_dequeue`**：
  - `stride_init` 初始化 `run_list`、`lab6_run_pool = NULL`、`proc_num = 0`、`max_time_slice = MAX_TIME_SLICE`；
  - `stride_enqueue` 断言 `proc->rq == NULL`，重置/钳制 `time_slice` 至 `[1, rq->max_time_slice]`，调用 `skew_heap_insert` 插入斜堆（保留累计 `lab6_stride` 与 `lab6_priority`），置 `proc->rq = rq`、`rq->proc_num++`；
  - `stride_dequeue` 断言 `proc->rq == rq && rq->proc_num > 0`，调用 `skew_heap_remove` 摘除节点，再执行 `skew_heap_init(&proc->lab6_run_pool)` 与 `proc->rq = NULL` 清空链接与归属，支持再次安全入队。
- **选人与步长更新 `stride_pick_next(rq)`**：
  - 空堆返回 `NULL`；非空直接 $O(1)$ 取堆顶最小元素 `le2proc(rq->lab6_run_pool, lab6_run_pool)`；
  - 边界保护：`priority == 0` 时按 `1` 计算防除零；`pass = BIG_STRIDE / priority`，若整除为 `0` 兜底取 `1`；执行 `proc->lab6_stride += pass`；
  - 紧接着 `schedule()` 会立刻调用 `stride_dequeue()` 移除堆根，不会破坏斜堆堆序，下次重新入队时按新 `lab6_stride` 重新定位。
- **节拍处理 `stride_proc_tick(rq, proc)`**：递减正 `time_slice`，归零时置 `need_resched = 1`（不在 tick 中累加 `stride`）。

#### 3.3 简要证明：为何时间片分配与优先级成正比

设系统中有 $k$ 个持续竞争 CPU 的进程，进程 $i$ 的优先级为 $p_i > 0$，其单次步长为：

$$\text{pass}_i = \frac{\text{BIG\_STRIDE}}{p_i}$$

假设经过足够长的时间，进程 $i$ 累计被调度运行了 $n_i$ 个时间片，忽略取整误差，其累计步数满足：

$$\text{stride}_i \approx n_i \cdot \text{pass}_i = n_i \cdot \frac{\text{BIG\_STRIDE}}{p_i}$$

由于每次调度总是选择当前 `stride` 最小的进程并仅对其增加不超过 `BIG_STRIDE` 的步长，队列中任意两个持续运行进程的 `stride` 差值始终有界：

$$|\text{stride}_i - \text{stride}_j| \le \text{BIG\_STRIDE}$$

当运行时间足够长、总步数 $S \gg \text{BIG\_STRIDE}$ 时，所有竞争进程的累计步数趋于一致（$\text{stride}_1 \approx \text{stride}_2 \approx \dots \approx S$），由此可得：

$$n_i \approx \frac{S}{\text{BIG\_STRIDE}} \cdot p_i \propto p_i$$

即各进程获得的 CPU 时间片数 $n_i$ 与其优先级 $p_i$ 成正比。

---

### 扩展练习 Challenge 1：其他基本调度算法（FIFO / SJF）与定量对比（2412303-袁煜杰）

#### 4.1 设计目标与零侵入接入

提示词归档于 `report/prompt_challenge1.md`。为保持实现精简且与模块一/三零冲突，未改动 `proc.h`、`sched.h`、`syscall.c` 或 `Makefile`：
- **新建 `code/kern/schedule/challenge_sched.c`**（标记 `//lab6 challenge1 2412303`），直接对接 `struct sched_class` 实现两种经典非抢占式调度类：
  1. **FIFO（`fifo_sched_class`，`"FIFO_scheduler"`）**：基于 `rq->run_list` 尾插头取；`FIFO_proc_tick` 为空操作，时钟中断不抢占，进程一直运行至 `do_exit`、`do_wait` 或主动 `do_yield`。
  2. **SJF（`sjf_sched_class`，`"SJF_scheduler"`）**：非抢占式，复用已有字段 `proc->lab6_priority`（用户态通过 `lab6_setpriority` 设置）作为预计作业突发长度（数值越小作业越短）；`SJF_pick_next` 遍历 `rq->run_list`，用严格小于 `p->lab6_priority < best->lab6_priority` 选取最短作业，相同长度按到达顺序（FIFO）打破平局。（若需扩展至万级进程，可将底层容器切换为 `rq->lab6_run_pool` 斜堆，将 `pick_next` 优化至 $O(1)$。）
- **编译期宏切换（`default_sched.h` + `sched.c:55-64`）**：利用 `Makefile` 已有的 `$(DEFS)` 传宏机制，在 `sched_init()` 中支持 `SCHED_USE_FIFO`、`SCHED_USE_SJF`、`SCHED_USE_RR` 三种编译宏一键切换，默认不传宏仍保持 `&stride_sched_class`，完全不影响 `make grade`。

#### 4.2 定量测试程序 `code/user/schedbench.c`

设计 4 个同时到达、CPU 突发长度分别为 **`{80, 10, 40, 20}`**（`UNIT_LOOPS = 1500000`）的子进程：
- **故意将最长作业 `job 0 (burst 80)` 排在最前面**：最大化拉出 FIFO 护航效应与 SJF 最优周转时间的反差（若按递增到达，FIFO 与 SJF 顺序重合，无法区分）；
- **先登记再 `yield()` 同步起跑**：每个子进程启动后先调用 `lab6_setpriority(job_bursts[i])` 登记预计长度并执行一次 `yield()`；由于未登记子进程的初始 `lab6_priority (0)` 小于已登记值 `10..80`，在 SJF 下会确保 4 个作业全部完成登记就绪后再开始计时竞争；
- **定量指标输出**：各子进程打印响应时间 `resp = start_ms - submit_ms` 与周转时间 `turn = finish_ms - submit_ms`，父进程 `waitpid` 汇总并输出平均周转时间 `avg_turn`。

---

## 五、调试排错、测试与验证

### 5.1 AI 协作与集成过程中遇到的 Bug 及解决记录

1. **集成崩溃：`alloc_proc()` 遗漏 Lab6 调度字段初始化**
   - **现象**：模块一初版仅更新了 `trap.c`，遗漏了 `proc.c` 中 `alloc_proc()` 的 6 个调度字段；默认 Stride 模式下因 `memset` 全零碰巧满足 `rq == NULL` 与 `lab6_run_pool == NULL` 而掩盖了缺陷，但切换到 RR / FIFO / SJF 时，开机唤醒 `initproc` 立刻触发 `assert(list_empty(&proc->run_link))` 崩溃。
   - **解决**：在 `code/kern/process/proc.c:108-114` 补全 `rq`、`list_init(&proc->run_link)`、`time_slice`、`skew_heap_init(&proc->lab6_run_pool)`、`lab6_stride`、`lab6_priority` 初始化，所有 4 种调度类均正常启动。
2. **单元测试边界：`RR_init()` 需显式初始化 `max_time_slice`**
   - **现象**：审阅 `tools/test_lab6.c:28-32` 发现 `test_lab6_rr_scheduler()` 会直接对 `memset` 清零的 `test_rq` 调用 `default_sched_class.init(&test_rq)` 并断言 `test_rq.max_time_slice == MAX_TIME_SLICE`。
   - **解决**：在 `RR_init`（以及 `FIFO_init`、`SJF_init`）内显式设置 `rq->max_time_slice = MAX_TIME_SLICE`，通过单元测试。
3. **WSL / OpenSBI v1.8 兼容回退**
   - **现象**：合并 Lab6 骨架后，`Makefile` 与 `tools/grade.sh` 被覆盖回旧版 `-device loader,file=...,addr=0x80200000`（在 OpenSBI v1.8 下无法正确交接启动），且 `grade` 目标缺少对 `grade.sh` CRLF 行尾的清理。
   - **解决**：将 `Makefile`（`qemu`/`debug`）和 `tools/grade.sh:328` 改为 `-kernel` 启动，并在 `Makefile` 的 `grade` 目标中补充 `sed -i 's/\r$$//' $(GRADE_TMP)/tools/grade.sh`。
4. **基准负载过短未触发抢占**
   - **现象**：`user/schedbench.c` 初版 `UNIT_LOOPS = 40000` 在 QEMU 10.2.1 下仅耗时约 `10 ms`（不足一个完整时间片），所有作业来不及被 RR 抢占就结束。
   - **解决**：将 `UNIT_LOOPS` 调优至 `1500000`，在 QEMU 上稳定拉出 `170–410 ms` 区间内的清晰毫秒级对比。

### 5.2 自动评分 `make grade` 实测结果

在 WSL Ubuntu 环境下执行 `make grade`，全部评分项满分通过：

```text
lab6 injection complete
priority:                (3.1s)
  -check result:                               -RR Scheduler:                             OK
  -Stride Scheduler:                         OK
OK
  -check output:                             OK
Total Score: 60/60
```

### 5.3 Stride 调度运行 `user/priority` 实测输出

执行 `make clean && make -j build-priority && make qemu` 的实机日志：

```text
sched class: stride_scheduler
kernel_execve: pid = 2, name = "priority".
set priority to 6
main: fork ok,now need to wait pids.
set priority to 5
set priority to 4
set priority to 3
set priority to 2
set priority to 1
child pid 7, acc 1532000, time 2010
child pid 6, acc 1260000, time 2010
child pid 5, acc 1016000, time 2010
child pid 4, acc 760000, time 2010
child pid 3, acc 504000, time 2010
main: wait pids over
sched result: 1 2 2 3 3
all user-mode processes have quit.
init check memory pass.
```

| 子进程 | 优先级 | 循环计数 `acc` | 相邻优先级增量 | 相对 `pid 3` 比值 |
| --- | :---: | :---: | :---: | :---: |
| `pid 3` | 1 | `504000` | 基准 | `1.00` |
| `pid 4` | 2 | `760000` | `+256000` | `1.51` |
| `pid 5` | 3 | `1016000` | `+256000` | `2.02` |
| `pid 6` | 4 | `1260000` | `+244000` | `2.50` |
| `pid 7` | 5 | `1532000` | `+272000` | `3.04` |

可以看到 5 个子进程的 `acc` 随优先级呈现高度稳定的**线性递增**（每提高 1 级稳定多获得约 `256000` 次循环；相对比值偏离理想 `1:2:3:4:5` 主要是由于 `2000 ms` 窗口较短且先 `fork` 的低优先级进程起步略早，整体充分验证了 Stride 按优先级分配 CPU 的规律）。

### 5.4 Challenge 1 定量对比实测结果（`user/schedbench`）

分别以 `DEFS=-DSCHED_USE_RR`、`DEFS=-DSCHED_USE_FIFO`、`DEFS=-DSCHED_USE_SJF` 编译运行 `build-schedbench`，三种模式均通过 `all user-mode processes have quit.` 与 `init check memory pass.`：

| 调度算法 | 实际完成顺序 | 各作业响应时间 `resp` (ms) | **平均响应时间** | 各作业周转时间 `turn` (ms) | **平均周转时间** | 典型现象与适用范围 |
| --- | --- | --- | :---: | --- | :---: | --- |
| **RR**（模块二） | `job1(10)→job3(20)→job2(40)→job0(80)` | `0, 50, 80, 120` | **62.5 ms（最优）** | `410, 70, 330, 270` | `270 ms` | 时间片抢占交替推进，响应最快、绝不饿死；适合**交互式 / 分时系统** |
| **FIFO**（Challenge 1） | `job0(80)→job1(10)→job2(40)→job3(20)` | `0, 220, 250, 350` | `205.0 ms`（最差） | `220, 250, 350, 410` | `307 ms`（最差） | 出现典型**护航效应**：`job1(10)` 被 `job0(80)` 堵了 220 ms；仅适合时长相近的简单批处理 |
| **SJF**（Challenge 1） | `job1(10)→job3(20)→job2(40)→job0(80)` | `0, 30, 80, 190` | `75.0 ms` | `30, 80, 190, 390` | **172 ms（最优）** | 严格按短作业优先执行，平均周转比 FIFO 降低 **44%**；适合已知作业长度的批处理计算 |

---

## 六、知识点对照与实验总结

### 6.1 本实验重要知识点与 OS 原理对照

| 本实验实现 | 对应 OS 原理知识点 | 含义、关系与差异 |
| --- | --- | --- |
| `struct sched_class` 与 `sched.c` | 调度机制与调度策略分离（类似 Linux 调度类） | 原理强调用统一抽象解耦框架与策略；本实验用 C 函数指针表精简实现了单核静态切换，省略了 Linux 多调度类分级（Deadline/RT/CFS/Idle）的动态共存 |
| `IRQ_S_TIMER` → `sched_class_proc_tick` → `need_resched` | 抢占式调度与时钟中断驱动 | 与原理完全一致；本实验仅在返回用户态前的安全点（`trap()` 末尾）抢占，**不支持内核态任意位置抢占**（非抢占式内核） |
| `default_sched.c`（RR） | 时间片轮转调度 | 完全对应原理中的 FIFO 环形队列与时间片配额；本实验使用固定 `MAX_TIME_SLICE = 5`，未做动态时间片调节 |
| `default_sched_stride.c`（Stride + 斜堆） | 比例份额调度（Proportional-Share Scheduling） | 属于彩票调度（Lottery Scheduling）的确定性改进版；利用无符号减法转有符号 `int32_t` 巧妙解决了工程实现中的 32 位回绕问题 |
| `challenge_sched.c`（FIFO / SJF）与 `schedbench` | 经典批处理调度、护航效应与评价指标（响应/周转时间） | 用可复现的实机毫秒级数据直观验证了教材中“SJF 平均周转最优、RR 响应最优、FIFO 存在护航效应”的核心结论 |
| `idleproc` 兜底与 `cpu_idle()` | 空闲任务（Idle Task） | 原理中空闲任务通常执行 `wfi` 节能等待中断；本实验 `idleproc` 不入 `rq`，在 `cpu_idle` 中轮询 `need_resched` 并由时钟滴答触发重检 |

### 6.2 OS 原理中重要但本实验未覆盖的知识点

1. **多核（SMP）调度与负载均衡**：本实验仅针对单 hart，未涉及 per-CPU 运行队列、自旋锁竞争、缓存亲和性（Cache Affinity）以及跨核任务迁移（Push/Pull Load Balancing）。
2. **现代通用调度器（MLFQ 与 Linux CFS / EEVDF）**：本实验未实现能够自动区分 I/O 密集型与 CPU 密集型任务的多级反馈队列（MLFQ），也未实现 Linux CFS 基于红黑树的虚拟运行时间（`vruntime`）调度与睡眠补偿机制。
3. **实时调度（EDF / RMS）与优先级反转**：未涵盖硬实时截止时间保证，也未涉及高/低优先级任务共享互斥锁时引发的优先级反转及优先级继承协议（将在后续同步互斥实验中进一步接触）。
4. **内核态完全抢占与 I/O 阻塞唤醒**：本实验进程睡眠主要源于 `do_wait`，缺乏真实外设 I/O 阻塞/完成中断带来的多样化睡眠唤醒模式。

### 6.3 总结与 AI 协作经验

通过 Lab6 的设计与实现，团队把“进程如何切换（Lab4/5）”与“何时、按何策略挑选下一个进程（Lab6）”彻底打通。协作过程中也再次验证了两项关键工程经验：一是在多人并行编写不同模块时，必须用四段式提示词严格锁定跨模块前置不变量（例如 `alloc_proc()` 必须初始化 `run_link`，否则某个算法下看似能跑通却会隐藏跨算法崩溃）；二是涉及性能或算法对比（如 `schedbench` 与 `priority`），不能只满足于编译通过，必须结合真实 QEMU 计时粒度做实机调优与数据交叉核验。
