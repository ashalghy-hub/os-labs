[PROMPT]
**任务**：修改文件 `code/kern/process/proc.c`，实现 Lab5 功能模块四“其余系统调用功能”，补全 `do_exit`、`do_yield` 与 `do_kill` 三个进程生命周期控制函数，与模块一（`sys_exit`/`sys_yield`/`sys_kill`）及模块二（`do_wait`）协同闭合用户进程的退出、让出、终止与孤儿过继链路。

**操作要求**：你必须在项目中修改实际文件，而不是仅输出代码片段。仅在 `code/kern/process/proc.c` 中标有 `//lab5 function4 YOUR CODE` 的区域补全实现，保留 `lab5 function4` 标记并将 `YOUR CODE` 替换为学号 `2412303`。不得修改模块一、模块二或模块三标记区域，不得改变公开函数签名或引入本工程不存在的接口。

**输出要求**：直接进行文件操作，严格依据下面 `[RELY]`、`[GUARANTEE]`、`[SPECIFICATION]` 部分以及工程真实代码完成实现，保持代码风格与现有工程一致。

[RELY]
- 数据结构与常量（`kern/process/proc.h`、`kern/mm/mmu.h`、`libs/error.h`）：
  - `struct proc_struct` 相关字段：`state`、`pid`、`need_resched`、`parent`、`mm`、`pgdir`、`flags`、`exit_code`、`wait_state`、`cptr`、`yptr`、`optr`。
  - 状态与标志常量：`PROC_ZOMBIE`、`PF_EXITING`、`WT_CHILD`、`WT_INTERRUPTED`、`SATP_MODE_SV39 (8)`、`RISCV_PGSHIFT (12)`。
  - 错误码：`E_INVAL`、`E_KILLED`。
- 全局变量与可用内核接口（`kern/process/proc.h`、`kern/mm/pmm.h`、`kern/mm/vmm.h`、`kern/schedule/sched.h`、`kern/sync/sync.h`、`kern/process/proc.c`）：
  - 全局变量：`idleproc`、`initproc`、`current`、`boot_pgdir_pa`。
  - 内存与页表：`exit_mmap(mm)`、`put_pgdir(mm)`、`mm_destroy(mm)`、`mm_count_dec(mm)`、`flush_tlb()`、`write_csr(satp, ...)`。
  - 进程查找与调度：`find_proc(pid)`、`wakeup_proc(proc)`、`schedule()`、`local_intr_save(x)`、`local_intr_restore(x)`、`panic(...)`。
- 调用与测试约束（`kern/syscall/syscall.c`、`kern/trap/trap.c`、`tools/test_lab5.c`）：
  - `trap()` 返回用户态前会检查 `current->flags & PF_EXITING` 并调用 `do_exit(-E_KILLED)`，再检查 `current->need_resched` 并调用 `schedule()`。
  - `test_lab5_process_control()` 会断言：`do_yield() == 0 && current->need_resched` 以及 `do_kill(-1) == -E_INVAL`。
  - 禁止调用 `libs/riscv.h` 中的遗留 Sv32 `lsatp()`；切回内核根页表必须显式写入 Sv39 `satp` 并调用 `flush_tlb()`。

[GUARANTEE]
必须在 `code/kern/process/proc.c` 中实现以下 3 个函数，保持签名不变：
```c
int do_exit(int error_code);
int do_yield(void);
int do_kill(int pid);
```
- `do_exit()` 释放当前进程独享的用户地址空间但不释放自身内核栈和 PCB（留待父进程 `do_wait()` 回收），正确处理父进程唤醒与全部子进程过继给 `initproc`，调用 `schedule()` 后永不返回。
- `do_yield()` 标记重调度并返回 `0`。
- `do_kill()` 正确处理有效 PID、已带退出标记的进程与非法 PID 三种情况。

[SPECIFICATION]
## 1. do_exit
- **Pre-Condition**：由 `sys_exit`、`trap` 异常/退出检查、`do_execve` 失败路径或 `do_wait` 退出检查调用；`current` 有效。
- **Post-Condition**：
  1. 保护系统关键线程：若 `current == idleproc` 或 `current == initproc`，直接 `panic`。
  2. 回收用户地址空间：若 `current->mm != NULL`：
     - 先将 `satp` 切回内核根页表 `boot_pgdir_pa`（Sv39 格式）并调用 `flush_tlb()`，避免在释放页目录期间仍使用即将被释放的页表；
     - 若 `mm_count_dec(mm) == 0`，依次调用 `exit_mmap(mm)`、`put_pgdir(mm)`、`mm_destroy(mm)`；
     - 置 `current->mm = NULL`、`current->pgdir = boot_pgdir_pa`。
  3. 更新僵尸状态：置 `current->state = PROC_ZOMBIE`、`current->exit_code = error_code`。
  4. 关本地中断临界区内维护进程树与唤醒：
     - 若 `current->parent != NULL && current->parent->wait_state == WT_CHILD`，调用 `wakeup_proc(current->parent)`；
     - 遍历 `current->cptr` 链表，将每个子进程从当前进程摘下并头插挂入 `initproc->cptr`（更新 `yptr`、`optr` 与 `parent = initproc`）；若某过继子进程已是 `PROC_ZOMBIE` 且 `initproc->wait_state == WT_CHILD`，同步调用 `wakeup_proc(initproc)`。
  5. 恢复本地中断后调用 `schedule()` 切出 CPU；若 `schedule()` 意外返回则 `panic`。

## 2. do_yield
- **Pre-Condition**：`current` 有效。
- **Post-Condition**：
  - 将 `current->need_resched` 置为 `1`，返回 `0`（由 `trap()` 返回路径或调用方择机触发 `schedule()`）。

## 3. do_kill
- **Pre-Condition**：`pid` 为请求终止的目标进程编号。
- **Post-Condition**：
  - 调用 `find_proc(pid)` 查找目标进程：
    - 若不存在（含非法负数或越界 PID），返回 `-E_INVAL`。
    - 若目标进程已设置 `PF_EXITING`，返回 `-E_KILLED`。
    - 否则设置 `proc->flags |= PF_EXITING`；若 `proc->wait_state & WT_INTERRUPTED` 为真，调用 `wakeup_proc(proc)` 使其尽早从可中断睡眠中醒来并自行退出，最后返回 `0`。
