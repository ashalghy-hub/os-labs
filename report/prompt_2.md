[PROMPT]
**任务**：修改文件 `code/kern/process/proc.c`，实现 Lab5 功能模块二“创建加载第一个用户进程功能”，完成从 `idleproc` → `initproc` → `user_main` → 第一个用户进程装载并进入 U 态执行、最终由 `init_main` 等待回收全部用户进程并校验进程树和内存状态的完整闭环。

**操作要求**：你必须在项目中修改实际文件，而不是仅输出代码片段。仅在 `code/kern/process/proc.c` 中标有 `//lab5 function2 YOUR CODE` 的四个区域（`alloc_proc`、`kernel_thread`、`load_icode`/`do_execve`/`do_wait`、`kernel_execve`/`user_main`/`init_main`）补全或更新实现，保留 `lab5 function2` 标记并将 `YOUR CODE` 替换为学号 `2412303`。保留模块一（`trap.c`、`syscall.c`、`trapentry.S`）、模块三标记位（`copy_mm`/`do_fork`/`dup_mmap`/`copy_range`）及原有辅助函数（`setup_kstack`、`put_kstack`、`setup_pgdir`、`put_pgdir`、`set_links`、`remove_links`、`hash_proc`、`unhash_proc`、`find_proc` 等）的接口约定，不得修改无关模块或引入本工程不存在的接口。

**输出要求**：直接进行文件操作，严格依据下面 `[RELY]`、`[GUARANTEE]`、`[SPECIFICATION]` 部分以及工程真实代码完成实现，保持函数签名和代码风格与现有工程一致。

[RELY]
- 数据结构与常量（`kern/process/proc.h`、`kern/mm/memlayout.h`、`kern/mm/mmu.h`、`kern/mm/vmm.h`、`libs/elf.h`、`libs/error.h`）：
  - `struct proc_struct` 新增字段：`int exit_code`、`uint32_t wait_state`、`struct proc_struct *cptr, *yptr, *optr`。
  - 进程状态与等待标志：`PROC_UNINIT`、`PROC_SLEEPING`、`PROC_RUNNABLE`、`PROC_ZOMBIE`、`PF_EXITING`、`WT_CHILD`、`WT_INTERRUPTED`。
  - 用户地址空间常量：`USERBASE (0x00200000)`、`UTEXT (0x00800000)`、`USERTOP (0x80000000)`、`USTACKTOP (USERTOP)`、`USTACKPAGE (256)`、`USTACKSIZE (USTACKPAGE * PGSIZE)`、`KSTACKSIZE`。
  - 页表与 VMA 标志：`VM_READ`、`VM_WRITE`、`VM_EXEC`、`VM_STACK`；Sv39 PTE 位 `PTE_V`、`PTE_R`、`PTE_W`、`PTE_X`、`PTE_U`、`SATP_MODE_SV39 (8)`、`RISCV_PGSHIFT (12)`。
  - ELF 结构：`ELF_MAGIC`、`ELF_PT_LOAD`、`ELF_PF_X`、`ELF_PF_W`、`ELF_PF_R`、`struct elfhdr`、`struct proghdr`。
  - 错误码：`E_NO_MEM`、`E_INVAL`、`E_INVAL_ELF`、`E_BAD_PROC`、`E_KILLED`。
- 可用内核接口（`kern/mm/pmm.h`、`kern/mm/vmm.h`、`kern/mm/kmalloc.h`、`kern/schedule/sched.h`、`kern/sync/sync.h`、`kern/process/proc.c`）：
  - 内存管理：`kmalloc`、`kfree`、`kallocated`、`nr_free_pages`、`pgdir_alloc_page`、`page2kva`、`PADDR`、`flush_tlb`。
  - 虚拟内存：`mm_create`、`mm_destroy`、`mm_map`、`exit_mmap`、`user_mem_check`、`mm_count_inc`、`mm_count_dec`。
  - 进程管理：`setup_pgdir`、`put_pgdir`、`put_kstack`、`find_proc`、`unhash_proc`、`remove_links`、`set_proc_name`、`do_fork`、`do_exit`、`schedule`、`wakeup_proc`。
  - 现场与特权级切换：`forkrets(struct trapframe *tf)`（位于 `kern/trap/trapentry.S`，切 `sp` 至 `tf` 并跳 `__trapret` → `RESTORE_ALL` → `sret`）；`RESTORE_ALL` 在 `SSTATUS_SPP == 0` 时自动将 `sp + 36*REGBYTES` 写入 `sscratch` 作为下次 U→S 陷入的内核栈顶；`idt_init()` 已置位 `SSTATUS_SUM`；`local_intr_save`、`local_intr_restore`、`intr_disable`、`read_csr`、`write_csr`。
  - 用户程序内嵌宏：`__KERNEL_EXECVE`、`KERNEL_EXECVE`、`KERNEL_EXECVE2`（已在 `proc.c` 定义），构建时通过 `-DTEST`、`-DTESTSTART`、`-DTESTSIZE` 注入目标测试程序。
- 注意：
  - 禁止调用 `libs/riscv.h` 中的遗留 Sv32 `lsatp()`，切换 Sv39 页表必须显式写入 `write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) | (pgdir_pa >> RISCV_PGSHIFT))` 并调用 `flush_tlb()`。
  - 模块一的 `exception_handler()` 未将内核 `ebreak` 转发给 `syscall()`，因此 `kernel_execve()` 应直接调用 `do_execve()` 装载程序并构造 `current->tf`，随后关本地中断并经 `forkrets(current->tf)` 走 `__trapret` → `sret` 进入 U 态。

[GUARANTEE]
必须在 `code/kern/process/proc.c` 中实现或更新以下 8 个函数，保持签名不变：
```c
static struct proc_struct *alloc_proc(void);
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags);
static int load_icode(unsigned char *binary, size_t size);
int do_execve(const char *name, size_t len, unsigned char *binary, size_t size);
int do_wait(int pid, int *code_store);
static int kernel_execve(const char *name, unsigned char *binary, size_t size);
static int user_main(void *arg);
static int init_main(void *arg);
```
- 所有错误路径均须正确释放已申请的页表、VMA 与 `mm_struct`，不得造成内存泄漏。
- 完成后内核能够加载并切换到 `user/` 下的用户程序，并在全部用户进程退出后在 `init_main()` 中回收僵尸进程、校验进程链表与 `nr_process == 2`，输出评分脚本要求的标记行。

[SPECIFICATION]
## 1. alloc_proc
- **Pre-Condition**：`kmalloc` 与 `boot_pgdir_pa` 已就绪。
- **Post-Condition**：
  - 分配并清零 `struct proc_struct`（失败返回 `NULL`）。
  - 初始化 `state = PROC_UNINIT`、`pid = -1`、`pgdir = boot_pgdir_pa`、`exit_code = 0`、`wait_state = 0`、`cptr = yptr = optr = NULL`，并用 `list_init()` 初始化 `list_link` 与 `hash_link`。

## 2. kernel_thread
- **Pre-Condition**：`fn` 为有效内核线程入口函数指针。
- **Post-Condition**：
  - 在栈上清零临时 `struct trapframe tf`，设置 `tf.gpr.s0 = (uintptr_t)fn`、`tf.gpr.s1 = (uintptr_t)arg`、`tf.epc = (uintptr_t)kernel_thread_entry`。
  - 设置 `tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE`，保证恢复后停留在 S 态且由 `sret` 开启中断。
  - 调用并返回 `do_fork(clone_flags | CLONE_VM, 0, &tf)`。

## 3. load_icode
- **Pre-Condition**：`current->mm == NULL`（调用前旧地址空间已回收）；`current->tf` 指向当前进程内核栈顶的有效 `trapframe`；`binary` 指向长度为 `size` 的 ELF 镜像。
- **Post-Condition**：
  1. 校验 `binary != NULL` 且 `size >= sizeof(struct elfhdr)`，否则返回 `-E_INVAL_ELF`。
  2. 调用 `mm_create()` 创建新 `mm`（失败返回 `-E_NO_MEM`），调用 `setup_pgdir(mm)` 建立含内核映射的新页目录（失败清理 `mm`）。
  3. 校验 `elf->e_magic == ELF_MAGIC` 及程序头表范围未越界，遍历所有 `p_type == ELF_PT_LOAD` 的段：
     - 校验 `p_filesz <= p_memsz` 且 `[p_offset, p_offset + p_filesz]` 在 `size` 范围内，否则返回 `-E_INVAL_ELF` 并清理已建映射。
     - 将 `ELF_PF_R/W/X` 转换为 `vm_flags` 与 Sv39 用户页权限 `perm`（含 `PTE_U | PTE_V`；注意 Sv39 规定有 `PTE_W` 必须同时置 `PTE_R`，`PTE_X` 同步置 `PTE_R`）。
     - 调用 `mm_map(mm, ph->p_va, ph->p_memsz, vm_flags, NULL)` 建立 VMA。
     - 按页调用 `pgdir_alloc_page(mm->pgdir, la, perm)`，先清零整页再拷贝 `[p_va, p_va + p_filesz)` 的段内容，并对剩余 `[p_va + p_filesz, p_va + p_memsz)` 的 `.bss` 区间继续分配并清零。
  4. 调用 `mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE, VM_READ | VM_WRITE | VM_STACK, NULL)` 建立用户栈 VMA，并预分配栈顶 4 页（`USTACKTOP - PGSIZE` 至 `USTACKTOP - 4 * PGSIZE`，权限 `PTE_U | PTE_R | PTE_W | PTE_V`，整页清零）。
  5. `mm_count_inc(mm)`，绑定 `current->mm = mm`、`current->pgdir = PADDR(mm->pgdir)`，写入 Sv39 `satp` 并调用 `flush_tlb()`。
  6. 构造 `current->tf`：清零后设 `tf->gpr.sp = USTACKTOP`、`tf->epc = elf->e_entry`、`tf->status = (read_csr(sstatus) & ~(SSTATUS_SPP | SSTATUS_SIE)) | SSTATUS_SPIE`，返回 `0`。
  7. 任意一步失败按逆序释放：`exit_mmap(mm)` → `put_pgdir(mm)` → `mm_destroy(mm)`，返回负错误码。

## 4. do_execve
- **Pre-Condition**：`current` 有效；`name` 为长度为 `len` 的程序名指针（用户态调用时位于用户空间，内核线程调用时位于内核空间）。
- **Post-Condition**：
  1. 用 `user_mem_check(current->mm, (uintptr_t)name, len, 0)` 校验 `name`，失败返回 `-E_INVAL`。
  2. 将程序名截断至不超过 `PROC_NAME_LEN` 并拷贝到足长补零局部缓冲区 `local_name[PROC_NAME_LEN + 1]`。
  3. 若 `current->mm != NULL`，先切回 `boot_pgdir_pa` 并 `flush_tlb()`，再递减 `mm_count`；若归零则依次调用 `exit_mmap(mm)`、`put_pgdir(mm)`、`mm_destroy(mm)`，最后置 `current->mm = NULL`、`current->pgdir = boot_pgdir_pa`。
  4. 调用 `load_icode(binary, size)`：失败则调用 `do_exit(ret)` 终止当前进程；成功则 `set_proc_name(current, local_name)` 并返回 `0`。

## 5. do_wait
- **Pre-Condition**：`current` 有效；`pid == 0` 表示等待任意子进程，`pid != 0` 表示等待指定 PID 的子进程；`code_store` 可为 `NULL` 或可写退出码地址。
- **Post-Condition**：
  1. 若 `code_store != NULL` 且 `user_mem_check(current->mm, (uintptr_t)code_store, sizeof(int), 1)` 失败，返回 `-E_INVAL`。
  2. 查找匹配的子进程：
     - `pid != 0` 时调用 `find_proc(pid)`，仅当 `proc != NULL && proc->parent == current` 视作存在目标子进程；
     - `pid == 0` 时沿 `current->cptr` 与 `optr` 遍历全部子进程。
  3. 若找到状态为 `PROC_ZOMBIE` 的子进程：
     - 断言其非 `idleproc`/`initproc`；
     - 若 `code_store != NULL`，写入 `*code_store = proc->exit_code`；
     - 在关本地中断临界区内执行 `unhash_proc(proc)` 与 `remove_links(proc)`；
     - 调用 `put_kstack(proc)` 与 `kfree(proc)`，返回 `0`。
  4. 若存在匹配子进程但均未进入僵尸态：置 `current->state = PROC_SLEEPING`、`current->wait_state = WT_CHILD` 并调用 `schedule()`；被唤醒后若 `current->flags & PF_EXITING` 则调用 `do_exit(-E_KILLED)`，否则跳回重新查找。
  5. 若不存在任何匹配子进程，返回 `-E_BAD_PROC`。

## 6. kernel_execve
- **Pre-Condition**：运行于准备转为首个用户进程的内核线程（`user_main`）上下文中，`current->kstack` 有效。
- **Post-Condition**：
  - 将 `current->tf` 固定指向 `(struct trapframe *)(current->kstack + KSTACKSIZE) - 1`，确保 `RESTORE_ALL` 写入 `sscratch` 的值为内核栈顶 `current->kstack + KSTACKSIZE`。
  - 调用 `do_execve(name, strlen(name), binary, size)`；若返回非 0 则返回该错误码。
  - 成功时调用 `intr_disable()` 关本地中断，再调用 `forkrets(current->tf)` 经 `__trapret` → `RESTORE_ALL` → `sret` 进入用户态（永不返回）。

## 7. user_main
- **Pre-Condition**：由 `init_main()` 通过 `kernel_thread()` 创建并调度运行。
- **Post-Condition**：
  - 若定义了 `TEST` 宏，调用 `KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE)`；否则默认调用 `KERNEL_EXECVE(exit)`。
  - 若意外返回则 `panic`。

## 8. init_main
- **Pre-Condition**：`initproc`（PID 1）首次被调度执行。
- **Post-Condition**：
  - 记录初始空闲页数和内核已分配统计，调用 `kernel_thread(user_main, NULL, 0)` 创建首个用户过渡线程（失败则 `panic`）。
  - 循环执行 `while (do_wait(0, NULL) == 0) { schedule(); }` 直到全部用户进程（含过继的孤儿进程）退出并被回收。
  - 打印 `"all user-mode processes have quit.\n"`，断言 `initproc->cptr == NULL && initproc->yptr == NULL && initproc->optr == NULL`、`nr_process == 2` 以及 `proc_list` 中仅剩 `initproc`，再打印 `"init check memory pass.\n"` 并返回 `0`。
