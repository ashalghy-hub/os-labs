[PROMPT]
在 lab5 分支上实现 ucore Copy-on-Write。
参考基线为 20cea88dda748af69177ee800ab691145c69100c，源码根目录为 code/。
开工前核对当前 HEAD 和这些文件，保留工作区已有修改。

直接修改仓库，交付内核实现、可运行的测试和 report/cow.md。
普通 fork 创建独立 mm 和 Sv39 页表，父子共享已经映射的物理页。
原本可写的用户页在父子双方都变成只读 COW 页。
任一方首次写入时，仅解除写入方的 COW，另一方继续看到原内容。
覆盖用户指令写入和内核向用户缓冲区写入两条路径。
CLONE_VM 继续共享同一个 mm，保留共享写入语义。

Dirty COW 部分在报告中解释原漏洞的权限错误，以及本实现如何确保
写入依据当前 VMA、PTE 和物理页引用状态。用防御性测试验证只读页写入
会被拒绝、缺失映射和普通只读 PTE 不会被当成可写 COW 页处理。

[RELY]
- code/kern/mm/mmu.h 提供 PTE_V、PTE_U、PTE_R、PTE_W、PTE_X、
  PTE_A、PTE_D、PTE_SOFT、PTE_USER、PGSIZE。核对软件保留位的使用后，
  从 PTE_SOFT 选一位定义 PTE_COW。现有 PTE_USER 掩码不含这一位。
- code/kern/mm/pmm.c 和 pmm.h 提供 get_pte、pte2page、page2kva、
  alloc_page、free_page、page_ref、page_insert、tlb_invalidate。
  page_insert 已负责新增映射的引用计数、替换旧映射和 TLB 失效，
  同页重装权限时净引用数不变。
- code/kern/mm/vmm.c 和 vmm.h 提供 find_vma、VM_WRITE、VM_STACK、
  user_mem_check、dup_mmap、exit_mmap、lock_mm、unlock_mm。
  user_mem_check 只验证地址范围和 VMA 权限，仍需检查当前 PTE。
- copy_mm 已持有源 mm 锁调用 dup_mmap。目标 mm 尚未发布。
  dup_mmap 先挂接目标 VMA，失败后 copy_mm 可走
  exit_mmap → put_pgdir → mm_destroy 清理部分构造的地址空间。
- code/kern/trap/trap.c 的 exception_handler 当前没有 store page fault
  分支。code/libs/riscv.h 提供 CAUSE_STORE_PAGE_FAULT，故障地址取 tf->tval。
  vmm.c 注释中的 do_pgfault 不是已有实现。
- code/kern/process/proc.c 的 do_wait 在回收子进程前直接写 *code_store。
  code/kern/mm/vmm.c 的 copy_to_user 当前只检查 VMA，随后 memcpy。
- 按本分支的单 hart QEMU 环境实现和验证。报告需说明同步假设。

[GUARANTEE]
1. 在 code/kern/mm/mmu.h 定义 PTE_COW。
2. 在 code/kern/mm/pmm.c、pmm.h 新增明确的 COW 范围复制入口
   copy_range_cow，接收 VMA 权限。保留 copy_range 的既有接口和语义。
3. 修改 code/kern/mm/vmm.c 的 dup_mmap、copy_to_user，新增供两条
   写入路径复用的 COW 解析函数和 do_pgfault，并在 vmm.h 声明所需入口。
4. 修改 code/kern/trap/trap.c 的 exception_handler 和
   code/kern/process/proc.c 的 do_wait。核对 copy_mm、do_fork、
   exit_mmap 的成功与失败路径，必要时做最小改动。
5. 添加 code/user/cowtest.c 和可运行的内核侧回归测试。用户测试验证
   外部行为，内核测试验证 PTE、物理页、引用计数和失败回收。
6. 交付 report/cow.md，包含状态转换表、故障处理、同步依据、
   Dirty COW 对照说明、测试命令和实际结果。

[SPECIFICATION]
1. copy_range_cow / dup_mmap
   - 遍历 VMA 内已存在的用户叶 PTE。跳过缺失映射，保留 VMA 权限。
   - 对 VM_WRITE 且 PTE_W 的页，父子共享原物理页，两端都清 PTE_W、
     置 PTE_COW。已经是 COW 的页再次 fork 时继续共享并保留标记。
   - 真正只读的页可以共享，但必须保持原权限，且不加 PTE_COW。
     保留合法的 R/X/U 权限，只从 PTE 提取标志位来构造插入参数。
   - 每新增一个子 PTE 只增加一次物理页引用。更新父 PTE 后立即使
     对应 TLB 项失效，在父进程恢复执行或子进程可运行前完成。
   - fork 中途失败时，撤销子映射和页表并回收资源。允许已降级的
     父 PTE 保留 COW，由下一次写入在独占时原地恢复。说明这个
     选择，并测试 fork 失败后父进程仍能读写原数据。

2. COW 解析 / do_pgfault / exception_handler
   - 仅在有效用户地址、可写 VMA、有效用户叶 PTE、PTE_COW 已置位
     且 PTE_W 已清零时解除 COW。保留现有栈保护范围检查。
   - page_ref == 1 时原地恢复 PTE_W、清除 PTE_COW，不分配数据页。
     page_ref > 1 时分配一页、复制 PGSIZE 字节，再替换当前 mm 的
     映射，恢复写权限并清除 COW，旧页减少一次引用。
   - 在同一受保护区间内验证当前映射并完成更新。解释 VMA、
     PTE 和 Page.ref 分别受什么保护。不要拿锁前读取的状态直接
     提交写权限。说明 TLB 失效与旧页释放的顺序。
   - 分配失败返回 -E_NO_MEM，原映射、数据和引用计数保持一致。
     不为未映射地址、没有 COW 标记的只读页、load fault 或
     instruction fault 恢复写权限。
   - exception_handler 处理用户态 store page fault。成功时保持
     tf->epc 不变，让原 store 重试。失败走现有的用户异常退出路径。

3. copy_to_user / do_wait
   - copy_to_user 在写入前检查完整目标范围，逐页验证用户 PTE，
     对其中的 COW 页调用同一解析函数。准备失败时不能开始复制字节。
     核对 memcpy 使用的地址空间就是传入的 mm。
   - do_wait 使用受检的用户写入路径回传退出码。写入失败时返回错误，
     保留可等待的僵尸子进程。保留 code_store == NULL 的行为。
   - 回归测试让一个子进程退出，再由另一个仍存活的子进程持有
     code_store 所在的物理页。验证 wait 写入只改变父进程的映射及数据。
     这样可以覆盖内核写入时引用数大于 1 的路径。

4. 状态与测试
   - 在 report/cow.md 中分别记录映射状态和页引用数。状态表至少包含
     未映射、普通只读、私有可写、COW 且 ref > 1、COW 且 ref == 1。
     每行写明事件、前置条件、PTE 变化、引用计数变化和 TLB 操作。
   - 覆盖 fork 后物理页相同且父子均不可写、父先写、子先写、
     再次 fork、退出后独占恢复、真正只读页写入被拒绝、wait 回写、
     跨页 copy_to_user、fork 中途分配失败和首次写入时分配失败。
     用断言检查物理页身份和引用计数，不能仅凭最终输出判断用了 COW。
   - 运行 git diff --check、make -C code grade。用
     make -C code build-cowtest 选择用户测试，再使用本分支 grade.sh
     的 QEMU 启动参数运行。记录测试输出、工具链版本与未执行项，
     并在报告中给出内核侧测试的独立运行命令。
