#include <error.h>
#include <stdio.h>
#include <ulib.h>

#define PAGE_SIZE 4096

static volatile unsigned char data[2 * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));
static const unsigned char readonly __attribute__((section(".rodata.cowtest"))) = 0x5a;

static void check_fork_isolation(void)
{
    data[0] = 1;
    data[PAGE_SIZE] = 2;
    int pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        assert(data[0] == 1 && data[PAGE_SIZE] == 2);
        data[0] = 3;
        data[PAGE_SIZE] = 4;
        assert(data[0] == 3 && data[PAGE_SIZE] == 4);
        exit(0);
    }

    // Write before waiting, while this process may still have the old TLB entry.
    data[0] = 5;
    int status;
    assert(waitpid(pid, &status) == 0 && status == 0);
    assert(data[0] == 5 && data[PAGE_SIZE] == 2);
    data[PAGE_SIZE] = 6;
    assert(data[PAGE_SIZE] == 6);
}

static void check_wait_copyout(void)
{
    data[PAGE_SIZE - 2] = 0xa1;
    data[PAGE_SIZE - 1] = 0xa2;
    data[PAGE_SIZE] = 0xa3;
    data[PAGE_SIZE + 1] = 0xa4;
    int pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        int grandchild = fork();
        assert(grandchild >= 0);
        if (grandchild == 0)
        {
            exit(0x12345678);
        }

        uintptr_t status = (uintptr_t)&data[PAGE_SIZE - 2];
        assert(waitpid(grandchild, (int *)status) == 0);
        assert(data[PAGE_SIZE - 2] == 0x78 && data[PAGE_SIZE - 1] == 0x56);
        assert(data[PAGE_SIZE] == 0x34 && data[PAGE_SIZE + 1] == 0x12);
        exit(0);
    }

    int status;
    assert(waitpid(pid, &status) == 0 && status == 0);
    assert(data[PAGE_SIZE - 2] == 0xa1 && data[PAGE_SIZE - 1] == 0xa2);
    assert(data[PAGE_SIZE] == 0xa3 && data[PAGE_SIZE + 1] == 0xa4);
}

static void check_readonly_store(void)
{
    int pid = fork();
    assert(pid >= 0);
    if (pid == 0)
    {
        asm volatile("sb zero, 0(%0)" : : "r"(&readonly) : "memory");
        exit(0);
    }
    int status;
    assert(waitpid(pid, &status) == 0 && status == -E_KILLED);
}

int main(void)
{
    check_fork_isolation();
    check_wait_copyout();
    check_readonly_store();
    cprintf("cowtest pass.\n");
    return 0;
}
