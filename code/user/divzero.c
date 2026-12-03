#include <stdio.h>
#include <ulib.h>

int one = 1;
int zero;

int
main(void) {
    cprintf("value is %d.\n", one / zero);
    panic("FAIL: T.T\n");
}

