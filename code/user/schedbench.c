#include <ulib.h>
#include <stdio.h>

//lab6 challenge1 2412303

#define JOB_NUM 4
#define UNIT_LOOPS 1500000

static const unsigned int job_bursts[JOB_NUM] = {80, 10, 40, 20};

static void
burn_cpu(unsigned int units)
{
    volatile unsigned int x = 0;
    for (unsigned int u = 0; u < units; u++)
    {
        for (unsigned int k = 0; k < UNIT_LOOPS; k++)
        {
            x += k;
        }
    }
}

int
main(void)
{
    int pids[JOB_NUM];
    unsigned int submit_ms = gettime_msec();
    unsigned int total_turn = 0;

    for (int i = 0; i < JOB_NUM; i++)
    {
        int pid = fork();
        if (pid < 0)
        {
            panic("schedbench: fork failed.\n");
        }
        if (pid == 0)
        {
            // Register estimated burst length via lab6_priority, then yield once
            // so all jobs enter the ready queue before timed CPU bursts begin.
            lab6_setpriority(job_bursts[i]);
            yield();

            unsigned int start_ms = gettime_msec();
            burn_cpu(job_bursts[i]);
            unsigned int finish_ms = gettime_msec();

            unsigned int resp = start_ms - submit_ms;
            unsigned int turn = finish_ms - submit_ms;
            cprintf("job %d (pid %d, burst %u): resp=%u ms, turn=%u ms\n",
                    i, getpid(), job_bursts[i], resp, turn);
            exit((int)turn);
        }
        pids[i] = pid;
    }

    for (int i = 0; i < JOB_NUM; i++)
    {
        int turn = 0;
        waitpid(pids[i], &turn);
        total_turn += (unsigned int)turn;
    }

    cprintf("schedbench done: jobs=%d, avg_turn=%u ms\n",
            JOB_NUM, total_turn / JOB_NUM);
    return 0;
}
