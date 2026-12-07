# 操作系统实验报告

## 实验基本信息

| 项目               | 内容                                                                                     |
| ------------------ | ---------------------------------------------------------------------------------------- |
| **实验名称** | Lab 5：用户进程与系统调用                                                                  |
| **小组成员** | 2412303-袁煜杰、2413625-张龙飞、2413357-王逸凌                                           |
| **报告日期** | 2026-12-07                                                                               |
| **代码版本** | `lab5` 分支（`4e9b315`，含模块一至四实现与 Copy-on-Write 扩展）                        |

### 小组分工

| 成员           | 负责的练习或模块                                                                                                                                              |
| -------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 2412303-袁煜杰 | 模块二：创建加载第一个用户进程（`alloc_proc`、`kernel_thread`、`init_main`、`user_main`、`kernel_execve`、`do_execve`、`load_icode`、`do_wait`）；模块四：其余系统调用（`do_exit`、`do_yield`、`do_kill`） |
| 2413625-张龙飞 | 模块一：用户态系统调用（`exception_handler`、`syscall`、九个 `sys_*`、`RESTORE_ALL`）                                                                      |
| 2413357-王逸凌 | 模块三：复制用户进程（`do_fork`、`copy_mm`、`dup_mmap`、`copy_range`）；Challenge：Copy-on-Write                                                          |

---

## 一、实验目的

1. 理解用户态系统调用的完整链路：用户库按约定寄存器传参并执行 `ecall`，内核经异常入口、分发器把请求翻译成内核语义，再由异常返回路径把结果写回用户可见寄存器。
2. 掌握第一个用户进程的建立过程：内核线程如何经 `kernel_execve` 进入 trap 返回路径，ELF 如何被解析并装入新的地址空间，用户栈和特权级如何被设置成能由 `sret` 回到 U 态。
3. 实现用户进程的复制，理解"看得见的地址空间"与"运行所需的上下文"必须同时复制，以及共享地址空间与复制地址空间两条创建路径的区别。
4. 实现进程生命周期的闭环：退出、让出、终止与父进程等待回收如何在与调度器、页表回收的协作中保持一致。
5. 在 fork 的地址空间复制之上实现 Copy-on-Write，理解物理页引用计数、PTE 权限位与 TLB 三者的联动，并用有限状态自动机描述单个映射的状态转换。
6. 沿用结构化提示词定义实现规格，用源码审查、编译和 QEMU 运行检验结果，并区分代码审查结论与运行证据。

---

## 二、实验环境

小组 AI 编程环境沿用 Lab3、Lab4 报告的登记格式与配置：

| 成员           | AI 编程工具 | 底层模型          | 备注      |
| -------------- | ----------- | ----------------- | --------- |
| 2412303-袁煜杰 | Codex       | 6 astra ultra max | |
| 2413625-张龙飞 | Codex 插件  | 6.1-sol high      | |
| 2413357-王逸凌 | Codex       | 6 astra low | |

**说明：**

- **AI 编程工具**：指使用的终端工具、编辑器插件、桌面应用或浏览器界面。
- **底层模型**：指工具使用的模型及版本。上表为此前登记的配置，Lab5 各模块使用的具体版本未另行记录。

**测试环境：** WSL Ubuntu、`riscv64-unknown-elf-gcc` 14.2.0、QEMU 10.2.1、OpenSBI、`gdb-multiarch`（GNU gdb 17.1），RISC-V `virt` 单 hart。COW 扩展的测试在 GCC 14.2、QEMU 10.0.13、OpenSBI 1.6 下执行。

---

## 三、实验整体逻辑分析

### 3.1 本章节的逻辑主线

Lab5 在 Lab4 的内核线程、页表接口和 Trap 恢复之上，把系统从"只有内核线程在运行"推进到"用户程序真正执行"。四个模块沿一条主线衔接：模块一打开用户态进入内核的入口；模块二让第一个用户程序被装载并经 `sret` 进入 U 态；模块三让用户进程能够被复制；模块四让进程能够结束并被回收。

```text
proc_init → idleproc → kernel_thread(init_main) → initproc
  → init_main → kernel_thread(user_main) → kernel_execve
    → do_execve → load_icode → 装入 ELF、建用户栈、设置 trapframe
    → forkrets → __trapret → RESTORE_ALL → sret → U 态用户程序
  → 用户程序 ecall → __alltraps → trap → exception_handler → syscall → sys_*
    → do_fork / do_execve / do_wait / do_exit / do_yield / do_kill
  → do_wait 回收僵尸 → init_main 收束 → "init check memory pass."
```

其中 `do_fork` 在模块三中复制用户地址空间，`do_exit` 在模块四中回收它，`do_wait` 在模块二中完成僵尸回收，三者共用同一套 `mm_struct` 引用计数与进程树结构。

### 3.2 功能的逐步实现

| 阶段               | 实现文件                                                                                                        | 交给下一阶段的结果                                                    |
| ------------------ | --------------------------------------------------------------------------------------------------------------- | --------------------------------------------------------------------- |
| 系统调用入口与分发 | [trap.c](../code/kern/trap/trap.c)、[syscall.c](../code/kern/syscall/syscall.c)、[trapentry.S](../code/kern/trap/trapentry.S) | 用户请求按编号落到 `do_*`，结果写回 `a0`，能返回 U 态或 S 态        |
| 第一个用户进程     | [proc.c](../code/kern/process/proc.c)                                                                            | 进程拥有独立 `mm`、用户栈和可 `sret` 的 trapframe                    |
| 复制用户进程       | [proc.c](../code/kern/process/proc.c)、[vmm.c](../code/kern/mm/vmm.c)、[pmm.c](../code/kern/mm/pmm.c)            | 子进程继承 VMA 和页映射，并接入进程树与调度                          |
| 退出与终止         | [proc.c](../code/kern/process/proc.c)                                                                            | 进程变为僵尸、子进程过继给 `initproc`、父进程被唤醒并回收            |
| Challenge：COW     | [vmm.c](../code/kern/mm/vmm.c)、[pmm.c](../code/kern/mm/pmm.c)、[trap.c](../code/kern/trap/trap.c)                | fork 只共享物理页，首次写入才复制；权限判定以当前 PTE 与引用数为准   |

---

## 四、实验内容与实现

### 功能模块：模块一——用户态系统调用功能

**负责人：** 2413625-张龙飞

**目标文件：** [kern/trap/trap.c](../code/kern/trap/trap.c)、[kern/syscall/syscall.c](../code/kern/syscall/syscall.c)、[kern/trap/trapentry.S](../code/kern/trap/trapentry.S)，标记 `lab5 function1 2413625`。

#### 模块功能描述

这一部分负责把用户态通过 `ecall` 发起的请求接入内核，再把内核的处理结果写回到用户态寄存器中。`exception_handler` 只需关注 `CAUSE_USER_ECALL` 这一类情况，把系统调用异常转交给 `syscall`；`syscall` 再从当前进程的 trapframe 中取出系统调用号和参数并完成分发；各个 `sys_*` 函数则把统一编号的系统调用请求转换成具体内核语义。整条链路的关键点是，用户库只负责把参数放进约定寄存器并触发异常，真正的语义判断、权限检查和资源更新都在内核态完成，最后由异常返回路径把结果带回用户程序继续执行。

本模块需要更新和完善的函数有：

```c
void exception_handler(struct trapframe *tf)          // kern/trap/trap.c
void syscall(void)                                    // kern/syscall/syscall.c
static int sys_exit(uint64_t arg[])                   // kern/syscall/syscall.c
static int sys_fork(uint64_t arg[])                   // kern/syscall/syscall.c
static int sys_wait(uint64_t arg[])                   // kern/syscall/syscall.c
static int sys_exec(uint64_t arg[])                   // kern/syscall/syscall.c
static int sys_yield(uint64_t arg[])                  // kern/syscall/syscall.c
static int sys_kill(uint64_t arg[])                   // kern/syscall/syscall.c
static int sys_getpid(uint64_t arg[])                 // kern/syscall/syscall.c
static int sys_putc(uint64_t arg[])                   // kern/syscall/syscall.c
static int sys_pgdir(uint64_t arg[])                  // kern/syscall/syscall.c
```

各函数的实现说明如下：

| 核心函数                    | 实现说明                                                                                                                                                       |
| --------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `exception_handler()`     | 只在 `CAUSE_USER_ECALL` 分支先把 `tf->epc` 加 4，再调用 `syscall()` 一次；其余异常分支保持原有处理。                                                        |
| `syscall()`               | 从 `current->tf` 取 `a0` 作编号，先用完整寄存器位宽判断 `num < NUM_SYSCALLS` 且表项非空，再按顺序收集 `a1`–`a5` 五个参数调用处理函数，结果写回 `gpr.a0`。 |
| `sys_exit()`              | 把 `arg[0]` 作为退出码传给 `do_exit()`，进程层负责僵尸态与调度交接。                                                                                          |
| `sys_fork()`              | 把标志 0、用户栈指针 `tf->gpr.sp` 和本次 trapframe 传给 `do_fork()`；父进程得到子 PID 或负错误码，子进程返回 0 的现场由进程层准备。                        |
| `sys_wait()`              | `arg[0]` 为 PID，`arg[1]` 为可选的退出码存放地址；地址非空时用 `user_mem_check()` 按 `sizeof(int)` 检查可写性，失败返回 `-E_INVAL`，通过后转交 `do_wait()`。 |
| `sys_exec()`              | `arg[0]`–`arg[3]` 依次为程序名地址、名称长度、ELF 缓冲区地址和长度；先用 `user_mem_check()` 核对两段区间可读，失败返回 `-E_INVAL`，通过后转交 `do_execve()`。 |
| `sys_yield()`             | 调用 `do_yield()` 并返回其结果，实际调度时机由 `trap()` 返回路径处理。                                                                                        |
| `sys_kill()`              | 把 `arg[0]` 的 PID 传给 `do_kill()`，目标进程的状态变更由进程层完成。                                                                                        |
| `sys_getpid()`            | 直接返回 `current->pid`。                                                                                                                                      |
| `sys_putc()`              | 调用 `cputchar()` 输出 `arg[0]` 指定的一个字符，成功返回 0。                                                                                                  |
| `sys_pgdir()`             | 经静态辅助函数 `print_user_mappings()` 只读遍历用户地址范围，区分有效的下级页表项与叶子映射，输出区间和 `r/w/x` 权限；无可用用户页表时返回 `-E_INVAL`。  |
| `RESTORE_ALL`             | 依据保存的 `SSTATUS_SPP` 区分两条返回路径：返回 U 态时把 trapframe 上方的内核栈顶写入 `sscratch`，返回 S 态时保证 `sscratch` 为 0；最后才恢复 `sp`。      |

`exception_handler()` 先推进 `epc` 再分发，是为了让 `fork` 复制到的是可继续执行的现场，也避免 `exec` 更新程序入口之后 `epc` 再被移动。`syscall()` 的边界判断必须先于数组访问，空槽和越界编号都返回 `-E_INVAL`，负错误码在 RV64 寄存器中保留有符号值。

`RESTORE_ALL` 在 Lab3 纯内核版本的基础上扩展为支持 U 态与 S 态双向返回的完整宏。所有其他槽位读取完成之后才恢复 `x2`，否则后续 `LOAD` 会失去帧地址。

#### 实现迭代过程

[prompt_1.md](prompt_1.md) 把 `exception_handler`、`syscall`、九个 `sys_*` 和 `RESTORE_ALL` 分别写成规格，并明确 `user_mem_check()` 的检查方向和长度、拒绝地址加长度溢出的区间。容易引入的缺陷有两处：`epc` 推进与 `exec` 的先后顺序，以及分发表越界访问。两者都由规格预先约束。评分用例 `test_lab5_syscall()` 验证了 `SYS_getpid` 的返回值、`epc` 前移到 `0x1004` 和非法编号返回 `-E_INVAL`。

### 功能模块：模块二——创建加载第一个用户进程功能

**负责人：** 2412303-袁煜杰

**目标文件：** [kern/process/proc.c](../code/kern/process/proc.c)，标记 `lab5 function2 2412303`。

#### 模块功能描述

这一部分负责把系统从"只有内核线程在运行"推进到"第一个用户程序真正开始执行"。`proc_init` 先建立 idleproc，再由它创建 `init_main` 所在的内核线程；`init_main` 继续创建 `user_main`，并通过 `do_wait` 等待后续用户进程退出，保证第一个用户进程建立后，内核仍然能够收束整个启动流程。`user_main` 的职责不是长期执行业务逻辑，而是充当一个过渡内核线程，它通过嵌入到镜像中的用户程序二进制符号，调用 `kernel_execve` 把自己从内核线程转换成用户进程。`kernel_execve` 负责搭出从内核态回到用户态所需的执行上下文，`do_execve` 负责回收旧地址空间并触发新程序加载，`load_icode` 则负责解析 ELF、建立新的虚拟内存布局、装入代码段和数据段、创建用户栈并设置 trapframe，最终让 CPU 能从用户程序入口开始执行。

本模块需要更新和完善的函数有：

```c
static int init_main(void *arg)                                       // kern/process/proc.c
static struct proc_struct *alloc_proc(void)                           // kern/process/proc.c
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags) // kern/process/proc.c
int do_wait(int pid, int *code_store)                                 // kern/process/proc.c
static int user_main(void *arg)                                       // kern/process/proc.c
static int kernel_execve(const char *name, unsigned char *binary, size_t size) // kern/process/proc.c
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size) // kern/process/proc.c
static int load_icode(unsigned char *binary, size_t size)             // kern/process/proc.c
```

各函数的实现说明如下：

| 核心函数             | 实现说明                                                                                                                                                                     |
| -------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `alloc_proc()`     | 在 Lab4 基础上清零新增字段：置 `exit_code = 0`、`wait_state = 0`、`cptr/yptr/optr = NULL`，并初始化两条链表的内嵌节点。                                                     |
| `kernel_thread()`  | 在当前栈上清零临时 trapframe，`s0/s1` 保存函数和参数，`epc` 指向 `kernel_thread_entry`，`status` 保持 S 态并置 `SPIE`，再以 `CLONE_VM` 调用 `do_fork`。                     |
| `init_main()`      | 创建 `user_main` 内核线程，随后循环 `do_wait(0, NULL)` 直到没有子进程，最后断言进程树和进程数回到初始状态并打印 `init check memory pass.`。                              |
| `user_main()`      | 作为过渡内核线程，通过 `KERNEL_EXECVE` / `KERNEL_EXECVE2` 取内嵌在镜像中的用户二进制，调用 `kernel_execve` 把自己转换成用户进程。                                          |
| `kernel_execve()`  | 把 `current->tf` 放到内核栈顶，调用 `do_execve` 完成装载，然后关本地中断并经 `forkrets(current->tf)` 走 `__trapret` → `RESTORE_ALL` → `sret` 进入 U 态。                  |
| `do_execve()`      | 先校验程序名可读并复制到本地缓冲；若旧 `mm` 非空，先把 `satp` 切回 `boot_pgdir_pa` 并刷新 TLB，引用计数归零才 `exit_mmap` / `put_pgdir` / `mm_destroy`；再调用 `load_icode`。 |
| `load_icode()`     | 建新 `mm` 和页目录，校验 ELF 头与程序头表的边界，逐个 `PT_LOAD` 段 `mm_map` 并按页 `pgdir_alloc_page` 装入文件内容、清零 `.bss`，建用户栈 VMA 并预分配栈顶 4 页，最后写 `satp` 并构造 trapframe。 |
| `do_wait()`        | 按指定 PID 或任意子进程查找僵尸；没有僵尸但有子进程时置 `PROC_SLEEPING` 与 `WT_CHILD` 后 `schedule()`；找到后用 `copy_to_user` 写回退出码，再摘出哈希和进程树、释放内核栈与 PCB。 |

这条链路最容易出问题的是"上下文没有接上"。`kernel_execve()` 不能只调用 `do_execve()`，否则只完成内存准备而没有进入 trap 返回路径。`load_icode()` 必须把 `epc` 设为 `elf->e_entry`、`sp` 设为 `USTACKTOP`，并把 `sstatus` 的 `SPP` 与 `SIE` 清零、`SPIE` 置位，否则即使程序已装入内存也无法由 `sret` 回到 U 态。

`do_execve()` 先切回内核根页表再释放旧页目录，避免在释放期间继续使用即将被释放的页表。`do_wait()` 回收时先写退出码再摘链，顺序颠倒会让 `copy_to_user` 访问已释放的 `mm`。

#### 实现迭代过程

[prompt_2.md](prompt_2.md) 描述了从 `idleproc` 到第一个用户进程并回收的完整闭环，明确禁止使用遗留的 Sv32 `lsatp()`，要求显式写入 Sv39 `satp` 并调用 `flush_tlb()`。

- **提示词修订：** 规格把 `alloc_proc()` 的新增字段、`kernel_thread()` 的 `CLONE_VM` 标志、`load_icode()` 的失败清理链和 `kernel_execve()` 的返回路径分别固定，并说明模块一的 `exception_handler()` 未转发内核 `ebreak`，因此 `kernel_execve()` 直接走 `forkrets` 而不是靠 `ecall`。
- **实现约束：** `load_icode()` 对 `e_phoff`、`e_phnum`、`p_offset`、`p_filesz` 都做了越界校验，避免恶意或损坏的 ELF 读出镜像之外；用户栈只预分配栈顶 4 页，其余靠缺页扩展。

### 功能模块：模块三——复制用户进程功能

**负责人：** 2413357-王逸凌

**目标文件：** [kern/process/proc.c](../code/kern/process/proc.c)、[kern/mm/vmm.c](../code/kern/mm/vmm.c)、[kern/mm/pmm.c](../code/kern/mm/pmm.c)，标记 `lab5 function3 2413357`。

#### 模块功能描述

这一部分负责把父进程的执行环境复制成一个新的子进程，使子进程拥有自己的进程控制块、内核栈、trapframe 和用户地址空间映像。`do_fork` 是整条链路的总入口，它需要把子进程创建出来并接入进程树，同时准备好后续调度所需的执行上下文；`copy_mm` 是在 Lab4 已有实现基础上的更新点，它决定新进程是与父进程共享地址空间还是复制地址空间，在本实验的普通 fork 路径中主要体现为复制用户地址空间；`dup_mmap` 负责按 vma 粒度复制父进程的合法虚拟内存区域；`copy_range` 则负责按页粒度复制页面内容并建立新的页表映射。整体上，这条链路保证了子进程既能继承父进程看到的程序和数据，又能在之后独立运行、独立调度、独立退出。

本模块需要更新和完善的函数有：

```c
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)  // kern/process/proc.c
static int copy_mm(uint32_t clone_flags, struct proc_struct *proc)       // kern/process/proc.c
int dup_mmap(struct mm_struct *to, struct mm_struct *from)               // kern/mm/vmm.c
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share) // kern/mm/pmm.c
```

各函数的实现说明如下：

| 核心函数        | 实现说明                                                                                                                                                                   |
| --------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `do_fork()`   | 检查进程数上限，申请 PCB 和内核栈，调用 `copy_mm()` 与 `copy_thread()`；全部成功后才在关本地中断的临界区内分配 PID、挂哈希和进程树、唤醒子进程。失败时按 `mm` → 栈 → PCB 逆序释放。 |
| `copy_mm()`   | 父 `mm` 为空时直接返回（内核线程）；未带 `CLONE_VM` 时新建 `mm` 和页目录，在父 `mm` 锁内调用 `dup_mmap()`，失败则清理未发布的子地址空间；最后 `mm_count_inc` 并设置 `proc->mm` 与 `proc->pgdir`。 |
| `dup_mmap()`  | 逆序遍历父 VMA 链表，逐个 `vma_create` 并先挂入子链表再 `copy_range`，使中途失败时 `exit_mmap` 能完整回滚已装入的映射。                                                   |
| `copy_range()`| 按页遍历源页表；叶 PTE 有效时把同一物理页 `page_insert` 到子页表，再按 VMA 写权限决定是否收紧父 PTE 并失效该地址的 TLB。                                                |

进程复制必须同时复制"看得见的地址空间"和"运行所需的上下文"。`do_fork()` 里只做页表复制是不够的，`trapframe`、内核栈、进程关系和 PID 都要正确建立。`copy_mm()` 区分两条路径：带 `CLONE_VM` 的内核线程共享同一个 `mm`，普通 fork 复制地址空间；两者不能混为一谈。

`copy_range()` 采用"先装子页表、再收紧父 PTE"的顺序，保证任一时刻都存在可解析的映射。源页表项缺失时按 `PTSIZE` 跳过整张下级页表，不逐页 `get_pte`。目标页表尚未发布，失败时由 `exit_mmap` 释放已安装的引用；已降权的父映射保留原状态，后续按当时的实际引用数处理。

#### 实现迭代过程

[prompt_3.md](prompt_3.md) 给出四个函数的模块说明与接口约束。普通 fork 的 `copy_range()` 在引入 COW 之前按页分配新物理页并复制内容；扩展练习把它改为共享物理页、只调整权限位，这一改动同时改变了 `copy_range()` 的签名（第四个参数由 `share` 变为 `vm_flags`），以按 VMA 写权限决定是否设置 `PTE_COW`。

### 功能模块：模块四——其余系统调用功能

**负责人：** 2412303-袁煜杰

**目标文件：** [kern/process/proc.c](../code/kern/process/proc.c)，标记 `lab5 function4 2412303`。

#### 模块功能描述

这一部分负责把用户态系统调用中最常见的三类进程控制动作落到内核中，分别是进程退出、主动让出 CPU 和终止指定进程。`do_exit` 负责处理当前进程结束时的资源回收与状态切换，它不仅要释放当前进程不再需要的用户地址空间，还要把进程标记成僵尸态，并通知父进程来完成最后的回收；`do_yield` 负责把当前进程标记为需要重新调度，让调度器尽快为它寻找新的运行机会；`do_kill` 则负责向目标进程发送退出意图，使其在合适的时机结束执行并进入退出流程。三者共同构成用户程序生命周期中的"结束、让出和终止"这条控制线。

本模块要求实现的函数有：

```c
int do_exit(int error_code)   // kern/process/proc.c
int do_yield(void)            // kern/process/proc.c
int do_kill(int pid)          // kern/process/proc.c
```

各函数的实现说明如下：

| 核心函数       | 实现说明                                                                                                                                                                    |
| -------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `do_exit()`  | `idleproc` 与 `initproc` 退出直接 `panic`；有 `mm` 时先切回内核根页表并刷新 TLB，引用计数归零才拆除地址空间；置 `PROC_ZOMBIE` 与 `exit_code`；在关中断临界区内唤醒等待的父进程，并把全部子进程过继给 `initproc`；最后 `schedule()` 且永不返回。 |
| `do_yield()` | 置 `current->need_resched = 1` 并返回 0，实际调度时机交给 `trap()` 返回路径。                                                                                              |
| `do_kill()`  | `find_proc()` 找不到返回 `-E_INVAL`；已带 `PF_EXITING` 返回 `-E_KILLED`；否则置 `PF_EXITING`，若目标处于 `WT_INTERRUPTED` 可中断睡眠则唤醒它，返回 0。                     |

`do_exit()` 不释放自身内核栈和 PCB，留待父进程 `do_wait()` 回收，这与 `do_wait()` 的摘链顺序必须匹配，否则会出现僵尸无人回收或父进程永久睡眠。过继子进程时若某个子进程已是僵尸且 `initproc` 正在等待，需要同步唤醒 `initproc`，否则该僵尸会一直留到 `initproc` 下一次被唤醒。

`do_yield()` 只置标志而不直接调度，避免在系统调用中途切换上下文。`do_kill()` 只发退出意图，目标进程在回到 `trap()` 返回路径时检查 `PF_EXITING` 并自行退出，因此不涉及跨地址空间的资源回收。

#### 实现迭代过程

[prompt_4.md](prompt_4.md) 把三个函数的前置条件、后置条件和三种 `do_kill()` 情况分别写成规格，并明确 `do_exit()` 的清理顺序：先切页表、再减引用、最后改状态和进程树。评分用例 `test_lab5_process_control()` 验证了 `do_yield() == 0 && current->need_resched`、`do_kill(-1) == -E_INVAL` 和 `do_wait(-1, NULL) == -E_BAD_PROC`。

### Challenge：Copy on Write

**负责人：** 2413357-王逸凌

**目标文件：** [kern/mm/vmm.c](../code/kern/mm/vmm.c)、[kern/mm/pmm.c](../code/kern/mm/pmm.c)、[kern/trap/trap.c](../code/kern/trap/trap.c)，标记 `lab5 function3 2413357 update`。

实现 Copy on Write（COW）机制。当一个用户父进程创建自己的子进程时，父进程会把其申请的用户空间设置为只读，子进程可共享父进程占用的用户内存空间中的页面。当其中任何一个进程修改此用户内存空间中的某页面时，ucore 会通过 page fault 异常获知该操作，并完成拷贝内存页面，使得两个进程都有各自的内存页面，这样一个进程所做的修改不会被另外一个进程可见。设计报告见 [lab5-cow-check-result.md](lab5-cow-check-result.md)。

**实现要点：** Sv39 PTE 的 RSW 位 8 用作 `PTE_COW`。原本可写的父页经 fork 后在父子两侧均清除 `PTE_W`、设置 `PTE_COW`；真正的只读或只执行映射保留原权限并共享物理页，不加 COW 标志。每个有效的用户叶 PTE 持有一个数据页引用，引用数为 1 时在同一 PPN 上清除 COW 并恢复写权限，大于 1 时复制页内容并只替换故障进程的映射；替换或撤销 PTE 后先刷新 TLB，再释放旧页的映射引用。写入有两条路径：用户态 store page fault 由 `exception_handler()` 的 `CAUSE_STORE_PAGE_FAULT` 分支转交 `do_cow_fault()`，成功后保持 `sepc` 重试原指令；内核向用户缓冲区写回（`waitpid` 的退出码）由 `copy_to_user()` 在 `mm` 锁内解析 COW 页后经内核直接映射写入，跨页写入在所有页准备成功后才复制字节。

**状态转换：** 状态以单个 `(mm, VPN)` 为单位，`n` 是当前 PPN 的用户映射引用数。

| 状态            | PTE 和引用                     | 事件与结果                                                                       |
| --------------- | ------------------------------ | -------------------------------------------------------------------------------- |
| `U` 未映射      | 叶 PTE 缺失或 `V=0`            | fork 保持空洞；写缺页走失败路径                                                  |
| `W` 私有可写    | `V=1, W=1, COW=0, n=1`         | 普通写保持 `W`；普通 fork 后父子进入共享的 `C_N`                                 |
| `R` 永久禁写    | `V=1, W=0, COW=0`              | 普通 fork 增加物理页引用，两侧保持 `R`；写入被拒绝                               |
| `C_N` 多引用 COW | `V=1, W=0, COW=1, n>1`        | 读取无需拷贝；再 fork 增加引用；写入成功后写入侧进入新页的 `W`，旧页计数减 1；分配失败保留原 PTE 和引用 |
| `C_1` 单引用 COW | `V=1, W=0, COW=1, n=1`        | 写入在原 PPN 上进入 `W`；再 fork 回到 `C_N`                                      |

```mermaid
stateDiagram-v2
    direction TB
    state "私有可写" as W
    state "多引用 COW" as CN
    state "单引用 COW" as C1
    W --> CN : fork
    CN --> CN : 再 fork 或分配失败
    CN --> W : 写入侧得到新页
    CN --> C1 : 某个旧页映射只剩最后一个引用
    C1 --> W : 首次写恢复原页写权限
    C1 --> CN : 再 fork
```

**Dirty COW 的防护：** Dirty COW（CVE-2016-5195）是 Linux 处理私有只读映射的 COW 时出现的竞态，导致写入可能落到本应受保护的页上。该问题说明写权限必须对应最终被写入的当前映射：曾经处理过一次 COW 或持有一个物理页引用，都无法独立证明当前页可写。本实验路径使用内存中的用户页，没有 Linux 的 GUP、文件页缓存和对应的映射失效机制，因此不重现该竞态，而是验证同类的权限与生命周期不变量：真正的只读页在多次 fork 后仍无 COW 标志，用户态写入会被终止，内核写回也返回权限错误；写入的地址必须对应当前受锁保护的 PTE，仅当 COW 已解析且目标映射可写时内核才使用物理页的直接映射写入；分配失败时策略是保留原映射并返回 `-E_NO_MEM`，重试只能重新从当前 PTE 判定。参考 [Dirty COW 项目](https://dirtycow.ninja/) 和 [NVD CVE-2016-5195](https://nvd.nist.gov/vuln/detail/CVE-2016-5195)。

**思考题：该用户程序是何时被预先加载到内存中的？** 用户程序在编译链接阶段就被嵌入内核镜像。构建时每个用户程序被编译成 ELF，`objcopy` 把它转成二进制并以 `_binary_obj___user_<name>_out_start` / `_binary_obj___user_<name>_out_size` 这对符号暴露给内核；`KERNEL_EXECVE(x)` 宏在 `user_main()` 中引用这两个符号，把镜像内的地址和长度交给 `kernel_execve()`。因此用户程序在 `do_execve()` 被调用之前就已经位于物理内存中，`load_icode()` 只是把它从内核镜像拷贝到新进程的用户地址空间。

与常用操作系统的区别在于：Linux 等系统把可执行文件保留在磁盘上，`execve` 时由内核按需读取文件、映射页缓存，缺页时再从磁盘载入，页表项可以先建立而不分配物理页。而本实验把 ELF 直接内嵌进内核镜像，`load_icode()` 必须为每个 `PT_LOAD` 段逐页分配物理页并 `memcpy` 内容，装载是同步完成的，不存在"映射已建立但内容尚未到位"的中间状态。原因是本实验的内核没有文件系统，也没有磁盘驱动和页缓存，无法在运行时按路径打开并读取可执行文件；把用户程序内嵌进镜像是为了让 `kernel_execve()` 只需要一个内存地址和长度，代价是所有用户程序在启动前就已占用内核镜像空间，无法在不重新构建内核的情况下运行新程序。

---

## 五、测试与验证

### Makefile 评分流程

本次以课程 [Makefile 的 `grade` 目标](../code/Makefile) 为主要验证入口，在 `code/` 目录执行 `make grade`。`Makefile` 会优先选用 `$(GCCPREFIX)gdb`，若未安装则自动回退到 `gdb-multiarch`；如需指定其他 RISC-V GDB，仍可通过 `make grade GDB=<调试器路径>` 覆盖（不改变用例及计分规则）。

1. `make grade` 清理旧构建，将源码复制到临时评分目录，运行 [inject.py](../code/tools/inject.py) 注入课程测试（把 [test_lab5.c](../code/tools/test_lab5.c) 加入构建，并分别在 `proc_init()` 末尾插入 `test_lab5_process_create()`、在 `init_main()` 开头插入 `test_lab5_syscall()` 和 `test_lab5_process_control()`），并在临时副本中自动规范化 `tools/grade.sh` 的行尾换行符。
2. [grade.sh](../code/tools/grade.sh) 在副本中编译并启动 QEMU，启动参数为 `-machine virt -nographic -bios default -kernel bin/ucore.img`，串口输出写入评分日志。脚本先设置 `set arch riscv:rv64`，再用 GDB 运行到调试监控的 `readline` 断点后检查串口记录。
3. 每个用例除各自规定的输出外，还需通过 `default_check`：注入的三项测试 `[Test Process Create] PASS`、`[Test Syscall] PASS`、`[Test Process Control] PASS`，以及 PMM 与 VMM 的启动自检（`check_alloc_page()`、`check_pgdir()`、`check_boot_pgdir()`、`check_vma_struct()`、`check_vmm()`）。

### 课程评分测试用例

| 检查项                        | 注入位置             | 分值 | 实测        |
| ----------------------------- | -------------------- | ---: | ----------- |
| `check Process Create`      | `proc_init()` 末尾 |    7 | OK（7/7）   |
| `check Syscall`             | `init_main()` 开头 |    7 | OK（7/7）   |
| `check Process Control`     | `init_main()` 开头 |    7 | OK（7/7）   |
| 启动自检（PMM / VMM / 输出） | 每次启动             |    3 | OK（3/3）   |

**Process Create：** 测试在创建结果刚准备好、调度还没开始时运行。它核对 `current == idleproc`、idle 的 PID 为 0、状态为 `PROC_RUNNABLE`、`mm` 与 `tf` 均为空；再确认 init 的 PID 为 1、父线程是 idle、状态为 `PROC_RUNNABLE`、`context.ra/sp` 已设置。

**Syscall：** 测试构造一个 `cause = CAUSE_USER_ECALL`、`epc = 0x1000`、`a0 = SYS_getpid` 的 trapframe 挂到 `current->tf` 并调用 `exception_handler()`，断言 `epc` 前移到 `0x1004` 且 `a0` 等于 `current->pid`；再把编号置 0 复调一次，断言返回 `-E_INVAL`。

**Process Control：** 测试断言 `do_yield() == 0 && current->need_resched`、`do_kill(-1) == -E_INVAL` 和 `do_wait(-1, NULL) == -E_BAD_PROC`。

### 实际评分结果

在 WSL + GCC 14 + QEMU 10.2.1 环境下实测 `make grade` 退出码为 0，13 个用户程序用例全部通过，评分器输出：

```text
  -check result:                              OK
  -check output:                              OK
  ...（共 13 个用例）
Total Score: 130/130
```

13 个用例及其判定依据：

| 用例               | 关键判定输出                                                                                   |
| ------------------ | ---------------------------------------------------------------------------------------------- |
| `badsegment`     | `kernel_execve: pid = 2, name = "badsegment".`、`init check memory pass.`                    |
| `divzero`        | `value is -1.`、`init check memory pass.`                                                     |
| `softint`        | `all user-mode processes have quit.`、`init check memory pass.`                               |
| `faultread`      | 缺页读异常被处理，且不出现 `user panic at .*`                                                |
| `faultreadkernel`| 访问内核地址被拒绝，且不出现 `user panic at .*`                                              |
| `hello`          | `Hello world!!.`、`I am process 2.`、`hello pass.`                                            |
| `testbss`        | `Making sure bss works right...`、`testbss may pass.`，无 `user panic`                       |
| `pgdir`          | `I am 2, print pgdir.`、`init check memory pass.`                                             |
| `yield`          | `Back in process 2, iteration 0.`–`4.`、`All done in process 2.`、`yield pass.`             |
| `badarg`         | `fork ok.`、`badarg pass.`、`all user-mode processes have quit.`、`init check memory pass.`   |
| `exit`           | `I am the child.`、`waitpid.*ok.*`、`exit pass.`、`init check memory pass.`                   |
| `spin`           | `kill returns 0`、`wait returns 0`、`spin may pass.`、`init check memory pass.`               |
| `forktest`       | `I am child 31`/`19`/`13`/`0`、`forktest pass.`、`init check memory pass.`，且无失败标记     |

### COW 扩展的测试

COW 的测试不进入课程评分流程，通过 `COW_TEST=1` 单独构建：

```sh
make -C code clean
make -C code -j COW_TEST=1 build-cowtest
make -C code COW_TEST=1 qemu
```

| 测试                                        | 覆盖                                                                                                                                                         |
| ------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| [内核自检](../code/kern/mm/cow_test.c)      | fork 和再次 fork 的 PPN、PTE 位、引用计数；COW 分配失败；部分 fork 清理；独占原地恢复；只读和缺页拒绝；跨页失败时字节不变；全部回收后的 PMM 和堆计数          |
| [用户态回归](../code/user/cowtest.c)        | 父子分别写入后内容隔离；仍有亲属共享时 `waitpid` 跨两页写回；写 ELF 只读页时终止当前子进程                                                                |

两项测试分别输出 `COW kernel checks passed.` 和 `cowtest pass.`。只读页用例会打印一次 store page fault 的 trapframe，属于预期输出。最终输出 `init check memory pass.` 表示用户进程已回收。

内核自检通过替换 `pmm_manager` 的 `alloc_pages` 为限额版本注入分配失败，验证了两条关键不变量：COW 复制失败时保留原 PTE 与引用计数；`copy_range` 中途失败时子地址空间的已装入映射由 `exit_mmap` 完整回滚，而已降权的父映射仍能按实际引用数正确解析。

### 结果边界

课程评分未覆盖资源分配失败注入、触及进程上限、多 hart 并发和时间片抢占，这些不计入实测结论。COW 的多 hart 实现还需要同步跨地址空间的页引用并对其他 hart 执行 TLB shootdown，当前单 hart 实现依赖"内核中断处理不抢占这些路径、PMM 分配不睡眠"这一前提。

---

## 六、实验总结与收获

### 对操作系统的理解

| 本实验知识点                | 对应的 OS 原理                     | 联系和差异                                                                                                       |
| --------------------------- | ---------------------------------- | ---------------------------------------------------------------------------------------------------------------- |
| `ecall` 与系统调用分发    | 用户态与内核态的受控边界           | 用户库只负责按约定寄存器传参并触发异常，语义判断、权限检查和资源更新全在内核态；本实验没有安全审计和 seccomp 之类机制。 |
| `user_mem_check()`        | 用户指针不可信、地址空间隔离       | 内核不能直接信任用户传入的地址，必须结合当前 `mm` 判定区间合法性；本实验按访问方向和长度检查整个区间。             |
| ELF 装载与用户栈           | 程序映像、地址空间布局             | `load_icode()` 逐页分配并拷贝，不存在"映射已建立但内容未到位"的中间状态；真实系统按需从文件载入并依赖页缓存。   |
| fork 的地址空间复制        | 进程创建、地址空间继承             | 子进程继承 VMA 和页映射并拥有独立 PCB、内核栈和 trapframe；带 `CLONE_VM` 的路径共享 `mm`，对应线程创建。           |
| 僵尸态、过继与 `do_wait()` | 进程生命周期与资源回收             | 退出进程保留 PCB 和内核栈由父进程回收，孤儿过继给 `initproc`，避免僵尸泄漏和父进程永久睡眠。                       |
| COW 与物理页引用计数       | 共享资源、写时复制、缓存一致性     | 共享物理页并只读化，引用数为 1 时原地恢复写权限；权限判定必须依据当前 PTE 与引用数，而非历史处理记录。             |

本实验未实现文件系统、按需分页、页面置换、信号机制和完整的用户态内存管理。`load_icode()` 的装载是同步完成的，没有 `execve` 失败后的重试语义。这些边界解释了 Lab5 与后续实验的衔接：文件系统提供按路径加载程序的能力，缺页处理把装载推迟到真正访问时，COW 把复制推迟到真正写入时——三者都是"把工作推迟到必要时"的同一思路。

### AI 协作开发的经验

Lab5 的四个模块都沿用四段式提示词，最有用的仍然是可逐项验证的条件。模块一用 `epc` 前移量和非法编号返回值限定分发行为；模块二用 trapframe 的三个字段（`epc`、`sp`、`status`）限定能否 `sret` 到 U 态；模块三用"先装子页表、再收紧父 PTE"的顺序限定失败时的状态；模块四用 `do_kill()` 的三种返回值限定状态机。

COW 部分的经验是：把"什么情况下允许写入"写成可判定的条件（VMA 允许写 + 当前叶 PTE 满足 `V=U=R=COW=1, W=0` + 引用数），比描述"复制页面"更不易出错。生成后先对照源码检查结构布局与现有接口，再用编译和串口结果确认行为；预先规避的问题、实际审查修订与运行中观察到的现象分别记录，避免把代码审查结论当成运行证据。
