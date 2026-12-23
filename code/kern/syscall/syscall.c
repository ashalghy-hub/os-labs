#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <vmm.h>
#include <error.h>
#include <clock.h>

//lab5 function1 2413625
static int
sys_exit(uint64_t arg[])
{
    return do_exit((int)arg[0]);
}

static int
sys_fork(uint64_t arg[])
{
    struct trapframe *tf = current->tf;
    return do_fork(0, tf->gpr.sp, tf);
}

static int
sys_wait(uint64_t arg[])
{
    int *code_store = (int *)(uintptr_t)arg[1];
    struct mm_struct *mm = current->mm;
    if (code_store != NULL &&
        (mm == NULL || !user_mem_check(mm, (uintptr_t)code_store, sizeof(*code_store), 1)))
    {
        return -E_INVAL;
    }
    return do_wait((int)arg[0], code_store);
}

static int
sys_exec(uint64_t arg[])
{
    const char *name = (const char *)(uintptr_t)arg[0];
    size_t len = (size_t)arg[1];
    unsigned char *binary = (unsigned char *)(uintptr_t)arg[2];
    size_t size = (size_t)arg[3];
    struct mm_struct *mm = current->mm;

    if (mm == NULL || !user_mem_check(mm, (uintptr_t)name, len, 0) ||
        !user_mem_check(mm, (uintptr_t)binary, size, 0))
    {
        return -E_INVAL;
    }
    return do_execve(name, len, binary, size);
}

static int
sys_yield(uint64_t arg[])
{
    return do_yield();
}

static int
sys_kill(uint64_t arg[])
{
    return do_kill((int)arg[0]);
}

static int
sys_getpid(uint64_t arg[])
{
    return current->pid;
}

static int
sys_putc(uint64_t arg[])
{
    cputchar((int)arg[0]);
    return 0;
}

// At each Sv39 level, span is the virtual range covered by one entry.
static void
print_user_mappings(const pte_t *table, uintptr_t base, uintptr_t span)
{
    for (size_t i = 0; i < NPTEENTRY; i++)
    {
        uintptr_t start = base + i * span;
        if (start >= USERTOP)
        {
            break;
        }
        uintptr_t end = start + span;
        pte_t entry = table[i];
        if (end <= USERBASE || !(entry & PTE_V) ||
            ((entry & PTE_W) && !(entry & PTE_R)))
        {
            continue;
        }
        if (entry & (PTE_R | PTE_X))
        {
            if (entry & PTE_U)
            {
                cprintf("%016lx-%016lx %c%c%c\n",
                        (unsigned long)(start < USERBASE ? USERBASE : start),
                        (unsigned long)(end > USERTOP ? USERTOP : end),
                        (entry & PTE_R) ? 'r' : '-',
                        (entry & PTE_W) ? 'w' : '-',
                        (entry & PTE_X) ? 'x' : '-');
            }
        }
        else if (span > PGSIZE)
        {
            print_user_mappings(KADDR(PTE_ADDR(entry)), start, span / NPTEENTRY);
        }
    }
}

static int
sys_pgdir(uint64_t arg[])
{
    struct mm_struct *mm = current->mm;
    if (mm == NULL || mm->pgdir == NULL)
    {
        return -E_INVAL;
    }
    print_user_mappings(mm->pgdir, 0, PDSIZE);
    return 0;
}

static int
sys_gettime(uint64_t arg[])
{
    return (int)(ticks * 10);
}

static int
sys_lab6_set_priority(uint64_t arg[])
{
    lab6_set_priority((uint32_t)arg[0]);
    return 0;
}

static int (*const syscalls[])(uint64_t arg[]) = {
    [SYS_exit]              sys_exit,
    [SYS_fork]              sys_fork,
    [SYS_wait]              sys_wait,
    [SYS_exec]              sys_exec,
    [SYS_yield]             sys_yield,
    [SYS_kill]              sys_kill,
    [SYS_getpid]            sys_getpid,
    [SYS_putc]              sys_putc,
    [SYS_pgdir]             sys_pgdir,
    [SYS_gettime]           sys_gettime,
    [SYS_lab6_set_priority] sys_lab6_set_priority,
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

void
syscall(void)
{
    struct trapframe *tf = current->tf;
    // The user ABI puts the number in a0 and the arguments in a1-a5.
    uintptr_t num = tf->gpr.a0;
    int ret = -E_INVAL;
    if (num < NUM_SYSCALLS && syscalls[num] != NULL)
    {
        uint64_t args[] = {tf->gpr.a1, tf->gpr.a2, tf->gpr.a3,
                           tf->gpr.a4, tf->gpr.a5};
        ret = syscalls[num](args);
    }
    tf->gpr.a0 = (intptr_t)ret;
}
