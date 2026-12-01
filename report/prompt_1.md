[PROMPT]
任务：实现Lab5功能模块一“用户态系统调用功能”，补全exception_handler中的用户态ecall分支、syscall和九个sys_*处理函数，并完善RESTORE_ALL，使用户程序能够请求内核服务并从正确的现场继续执行。
目标位置：code/kern/trap/trap.c中标有//lab5 function1 YOUR CODE update exception_handler的位置，code/kern/syscall/syscall.c中标有//lab5 function1 YOUR CODE的位置及其分发表，code/kern/trap/trapentry.S中的RESTORE_ALL宏。
操作要求：必须在项目中修改实际文件，不能只输出代码片段。仅修改上述三个文件中与模块一直接相关的实现、必要声明和注释。保留trap()的现场挂接、调度逻辑和原有异常分支。模块二至四的进程管理功能通过现有do_*接口调用，由对应模块实现。
注释要求：保留lab5 function1标记，将所涉及的YOUR CODE替换为学号2413625。保留RESTORE_ALL中的原有实验标记，说明系统调用ABI和sscratch在两种返回路径中的含义，注释风格与工程一致。
测试环境：在已有WSL环境中使用RISC-V工具链验证。
输出要求：使用下面[RELY]、[GUARANTEE]、[SPECIFICATION]中的信息，以工程真实代码为准。完成后简要说明修改内容、系统调用的寄存器约定、U态和S态的异常返回路径，以及实际执行的编译与测试命令和结果。

[RELY]

- 编号由code/libs/unistd.h中的SYS_*定义。code/user/libs/syscall.c使用a0传编号，a1至a5传参数，通过ecall进入内核，并从a0取回结果。按本工程的约定实现。
- code/kern/trap/trap.c中的trap()在分发前保存原current->tf，将其指向本次trapframe，分发后恢复原指针。trap_dispatch()区分中断和同步异常，CAUSE_USER_ECALL由code/libs/riscv.h定义。
- struct trapframe和struct pushregs定义在code/kern/trap/trap.h。相关字段为gpr.a0至gpr.a5、gpr.sp、status、epc和cause。trapframe中的status、epc分别对应sstatus、sepc。
- code/kern/syscall/syscall.c已有按SYS_*编号索引的syscalls分发表和NUM_SYSCALLS。分发表中存在空槽。code/libs/error.h定义了E_INVAL。
- code/kern/process/proc.h声明了do_exit(int error_code)、do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)、do_wait(int pid, int *code_store)、do_execve(const char *name, size_t len, unsigned char *binary, size_t size)、do_yield(void)和do_kill(int pid)，返回类型均为int。current提供本次系统调用涉及的pid、mm和tf。
- code/kern/mm/vmm.h声明了bool user_mem_check(struct mm_struct *mm, uintptr_t start, size_t len, bool write)。code/libs/stdio.h声明了void cputchar(int c)。
- 页表相关定义见code/kern/mm/pmm.h、mmu.h和memlayout.h，可通过current->mm->pgdir查看当前用户地址空间。pmm.h声明了print_pgdir(void)，当前框架中没有对应的内核定义。查看页表所需的补充逻辑可放在syscall.c的静态辅助函数中。
- trapentry.S中的SAVE_ALL保存36个REGBYTES大小的槽位，sp、sstatus、sepc分别对应槽位2、32、33。进入U态前sscratch用于保存内核栈顶，在内核中约定为0。__trapret在RESTORE_ALL后执行sret，forkrets也通过__trapret恢复现场。
- code/tools/test_lab5.c中的test_lab5_syscall把构造的trapframe挂到current->tf，调用exception_handler，检查SYS_getpid的结果、epc前移和非法编号返回-E_INVAL。

[GUARANTEE]
必须在code/kern/trap/trap.c中更新以下函数，保持签名不变：
    void exception_handler(struct trapframe *tf);

必须在code/kern/syscall/syscall.c中实现以下函数：
    void syscall(void);
    static int sys_exit(uint64_t arg[]);
    static int sys_fork(uint64_t arg[]);
    static int sys_wait(uint64_t arg[]);
    static int sys_exec(uint64_t arg[]);
    static int sys_yield(uint64_t arg[]);
    static int sys_kill(uint64_t arg[]);
    static int sys_getpid(uint64_t arg[]);
    static int sys_putc(uint64_t arg[]);
    static int sys_pgdir(uint64_t arg[]);

必须在code/kern/trap/trapentry.S中完善以下宏，保留其名称和调用方式：
    .macro RESTORE_ALL

确保分发表引用的处理函数在引用前已有定义或声明。可以添加模块内部使用的static辅助函数，保持公开接口及系统调用编号不变。
可返回的系统调用在本次trapframe的gpr.a0中提供结果。正常返回到ecall的下一条指令，成功的exec使用新程序现场，退出和调度继续由进程层处理。__trapret同时支持返回U态和S态。

[SPECIFICATION]
共同状态约束：

- 调用链为用户库 -> ecall -> __alltraps -> trap -> exception_handler -> syscall -> sys_*。本次用户态trapframe在分发期间由current->tf引用。
- 进程管理类处理函数从参数数组提取参数，并保留do_*返回值的语义。涉及用户地址时按实际访问方向和长度检查整个区间，拒绝地址加长度溢出的区间。
- 模块一负责异常入口、分发和返回。进程地址空间装载、复制及进程退出回收依照各自模块的接口约定处理。

exception_handler
前置：tf指向有效的同步异常现场。处理用户态ecall时，current->tf指向同一现场。
达成效果：当tf->cause为CAUSE_USER_ECALL时，先将tf->epc加4，再调用syscall()一次，结束当前分支。其他异常继续按现有分支处理。
注意：先推进epc，保证fork复制的是可继续执行的现场，也避免在exec更新程序入口之后再移动epc。

syscall
前置：current及current->tf有效，gpr.a0是系统调用编号，gpr.a1至gpr.a5是本次调用的参数槽位。
达成效果：可返回的系统调用将结果写入本次trapframe的gpr.a0，负错误码在RV64寄存器中保留有符号值。
情况一（有效编号）：编号在NUM_SYSCALLS范围内且表项有效时，按顺序收集五个64位参数，调用对应处理函数一次。
情况二（非法编号或空表项）：返回-E_INVAL。使用完整寄存器位宽判断编号范围，访问数组元素前先检查边界。

sys_exit
前置：arg[0]为进程退出码。
达成效果：将退出码传给do_exit。成功退出后由进程层交接调度。

sys_fork
前置：current->tf是已经推进epc的用户态现场。
达成效果：将普通fork的标志0、用户栈指针current->tf->gpr.sp和本次trapframe传给do_fork。父进程得到子PID或负错误码，子进程返回0的现场由进程层准备。

sys_wait
前置：arg[0]为PID，arg[1]为可选的退出码存放地址。
达成效果：按do_wait(int pid, int *code_store)的约定转交PID及地址，返回进程层结果。
情况一（地址为空）：传入NULL，等待完成后忽略退出码。
情况二（地址非空）：确保地址在当前用户地址空间中可写，检查长度为sizeof(int)。检查失败时返回-E_INVAL。

sys_exec
前置：arg[0]至arg[3]依次为程序名地址、名称长度、ELF缓冲区地址和缓冲区长度。
达成效果：核对程序名和ELF缓冲区在当前用户地址空间中的可读范围，校验通过后按do_execve的签名转交参数。成功时异常返回使用进程层设置的新入口、用户栈和特权状态。
注意：地址按uintptr_t保留完整宽度。按给定长度检查用户地址，检查失败时返回-E_INVAL。用户库当前没有sys_exec封装，本模块完成内核SYS_exec分发和处理函数。

sys_yield
前置：当前进程有效。
达成效果：调用do_yield()并返回其结果，调度时机由已有trap返回路径处理。

sys_kill
前置：arg[0]为请求终止的进程PID。
达成效果：将PID传给do_kill并返回其结果，进程状态变更由进程层处理。

sys_getpid
前置：current有效。
达成效果：返回current->pid。

sys_putc
前置：arg[0]为待输出的字符。
达成效果：调用cputchar输出一个字符，成功返回0。

sys_pgdir
前置：current有效。
达成效果：输出当前进程的用户虚拟地址映射及其权限，成功返回0。根据Sv39区分有效的下级页表项与叶子映射，只读遍历用户地址范围。当前进程没有可用的用户页表时返回-E_INVAL。

RESTORE_ALL
前置：sp指向按SAVE_ALL布局构造的完整trapframe，保存的status和epc是本次返回应恢复的CSR值。
达成效果：恢复sstatus、sepc和通用寄存器，由后续的sret返回保存的特权级。
情况一（返回U态）：保存的SSTATUS_SPP为0。将trapframe上方的内核栈顶写入sscratch，再恢复用户sp，使下次U态trap能切换到内核栈。
情况二（返回S态）：保存的SSTATUS_SPP为1。保证sscratch为0并恢复内核sp，使后续S态trap继续使用当时的内核栈。
注意：原来Lab3的RESTORE_ALL宏仅用于纯内核、无用户态的系统。在其基础上扩展为支持用户态和内核态双向异常返回的完整上下文恢复宏。完成其余槽位的读取后再恢复sp，并保留__trapret和forkrets的入口约定。

验证要求：

- 使用工程的RISC-V编译参数分别编译trap.c、syscall.c和trapentry.S，检查接口签名、分发表声明、trapframe槽位和sp的恢复顺序。
- 使用现有test_lab5_syscall验证SYS_getpid、epc加4和非法编号返回-E_INVAL。另外核对分发表空槽、RV64编号越界、wait的NULL和不可写地址、exec的不可读缓冲区等边界情况。
- 具备运行条件时，用工程已有测试验证hello、badarg、forktest、yield和pgdir。用GDB检查U态ecall经过分发再返回，以及S态trap返回时的sepc、a0、sp和sscratch。
- 模块二至四尚未完成，先验证可独立编译的部分，记录受影响的链接和运行项。说明实际执行的命令、结果及未验证部分。
