# Lab 5 Copy-on-Write 设计报告

实验基线为 `lab5` 的 `20cea88dda748af69177ee800ab691145c69100c`。实现面向本实验的单 hart RV64 Sv39 内核。普通 `fork` 复制 VMA 和子页表结构，复用已映射的物理页。首次写入需要时才复制 4 KiB 数据页。带 `CLONE_VM` 的创建路径继续共享同一个 `mm` 和页表。

## 页表与引用计数

- Sv39 PTE 的 RSW 位 8 用作 `PTE_COW`。写权限由 VMA 的 `VM_WRITE` 和当前叶 PTE 一起判定。原本可写的父页经 `fork` 后在父子两侧均清除 `PTE_W`、设置 `PTE_COW`。后续 fork 已有的 COW 页时增加同一物理页的引用。真正的只读或只执行映射保留各自的 R/X 权限并共享物理页。
- 每个有效的用户叶 PTE 持有一个数据页引用。子页表先成功安装叶 PTE，再收紧父 PTE。子进程在地址空间和进程上下文建立后才发布。父 PTE 改动后立即对该虚拟地址执行 `sfence.vma`，避免父进程复用旧的可写 TLB 条目。
- 用户态 store page fault 使用 `stval` 定位地址。写入必须落在允许写入的 VMA 内，并指向同时满足 `V=U=R=COW=1、W=0` 的 PTE。处理成功后保持 `sepc`，重试原写指令。栈保护页仍由写权限检查拒绝。
- 引用计数为 1 时，在同一 PPN 上清除 COW 并恢复写权限。引用计数大于 1 时，复制页内容并仅替换故障进程的映射。替换或撤销 PTE 后先执行 TLB 刷新，再释放旧页的映射引用。

## 状态转换

状态以单个 `(mm, VPN)` 为单位。表中的 `n` 是当前 PPN 的用户映射引用数。同一物理页引用数变化时，剩余映射可在 `C_N` 与 `C_1` 间转换，即使其 PTE 没变。

| 状态 | PTE 和引用 | 事件与结果 |
| --- | --- | --- |
| `U` 未映射 | 叶 PTE 缺失或 `V=0` | `fork` 保持空洞。写缺页走失败路径 |
| `W` 私有可写 | `V=1, W=1, COW=0, n=1` | 普通写保持 `W`。普通 `fork` 后父子进入共享的 `C_N` |
| `R` 永久禁写 | `V=1, W=0, COW=0` | 普通 `fork` 增加物理页引用，两侧保持 `R`。写入被拒绝 |
| `C_N` 多引用 COW | `V=1, W=0, COW=1, n>1` | 读取无需拷贝。再 fork 增加引用。写入成功后写入侧进入新页的 `W`，旧页计数减 1。分配失败时保留原 PTE 和引用 |
| `C_1` 单引用 COW | `V=1, W=0, COW=1, n=1` | 写入在原 PPN 上进入 `W`。再 fork 回到 `C_N` |

任何有效状态撤销映射时，本映射进入 `U`。旧物理页在最后一个引用撤销时归还 PMM。某次 fork 若在中途分配失败，现有 `exit_mmap` 会释放未发布子地址空间的映射和页表。已经降权的父映射保留 COW 状态，之后按当时的实际引用数处理写入。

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

## 内核写回与同步

`waitpid` 可在等待子进程后向用户缓冲区写入退出码。真正写入时，`copy_to_user` 在 `mm_lock` 内检查整个跨度的 VMA 和当前叶 PTE，解析其中每个 COW 页，随后通过内核直接映射写入各页。跨页写入在所有页准备成功后才复制字节。若中途遇到缺页、只读页或内存不足，可能已有前缀页完成 COW，用户字节仍保持原值，僵尸进程也仍可再次等待。

`dup_mmap`、写缺页处理和 `copy_to_user` 共用地址空间锁。单 hart 上内核的中断处理不抢占这段路径，PMM 分配也不会睡眠。退出在切回内核页表且 `mm_count` 归零后拆除旧地址空间。这个硬件和调度模型支撑跨地址空间的数据页引用计数与本地 TLB 刷新。多 hart 实现还需要同步跨地址空间的页引用和对其他 hart 执行 TLB shootdown。

## Dirty COW 的防护回归

Dirty COW（CVE-2016-5195）是 Linux 在处理私有只读映射的 COW 时出现的竞态，导致写入可能落到本应受保护的页上。该问题说明写权限必须对应最终被写入的当前映射，曾经处理过一次 COW 或持有一个物理页引用，都无法独立证明当前页可写。Lab 5 的实验路径使用内存中的用户页，没有 Linux 的 GUP、文件页缓存和对应的映射失效机制。实验验证同类的权限与生命周期不变量。

- 真正的只读页在多次 fork 后仍无 COW 标志，用户态写入会被终止，内核写回也返回权限错误。
- 写入的地址必须对应当前受锁保护的 PTE。仅当 COW 已解析且目标映射可写时，内核才使用物理页的直接映射写入。
- 遇到无法定位的映射或引用仍共享时，测试检查原物理页字节及计数。分配失败时策略是保留原映射，申请重试只能重新从当前 PTE 判定。

参考 [Dirty COW 项目](https://dirtycow.ninja/) 和 [NVD CVE-2016-5195](https://nvd.nist.gov/vuln/detail/CVE-2016-5195)。

## 测试

在仓库根目录执行以下命令。默认使用工程配置的 `riscv64-unknown-elf-*` 和 `qemu-system-riscv64`。

```sh
make -C code clean
make -C code -j COW_TEST=1 build-cowtest
make -C code COW_TEST=1 qemu
```

若使用默认开启 PIE 的 Debian `riscv64-linux-gnu-gcc`，构建时追加 `GCCPREFIX=riscv64-linux-gnu- CC='riscv64-linux-gnu-gcc -fno-pie'`。切换 `COW_TEST` 配置前先清理构建目录。

| 测试 | 覆盖 |
| --- | --- |
| [内核自检](../code/kern/mm/cow_test.c) | fork 和再次 fork 的 PPN、PTE 位、引用计数，COW 分配失败、部分 fork 清理、独占原地恢复、只读和缺页拒绝、跨页失败时字节不变、全部回收后的 PMM 和堆计数 |
| [用户态回归](../code/user/cowtest.c) | 父子分别写入后内容隔离，仍有亲属共享时 `waitpid` 跨两页写回，写 ELF 只读页时终止当前子进程 |

在 GCC 14.2、QEMU 10.0.13 和 OpenSBI 1.6 下，两项测试分别输出 `COW kernel checks passed.` 和 `cowtest pass.`。只读页用例会打印一次 store page fault 的 trapframe，这属于预期输出。最终输出 `init check memory pass.` 表示用户进程已回收。

在普通启动模式下，初始进程返回后会输出 `initproc exit.`。原始 `lab5` 的 `forktest` 在通过及回收进程后也输出了同一条日志。

同一工具链下，现有 `make -C code grade` 的 13 个用例全部通过，得分为 `130/130`。
