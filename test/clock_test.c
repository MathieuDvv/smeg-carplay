/* now_ms() has to run evenly: a plain tick * 1000 / 500 jumps back after 2 h 23 min. */
#include <assert.h>
#include <stdio.h>
#include "now_ms.h"
int main(void)
{
    unsigned before = 0;
    for (unsigned t = 0; t < 30u * 86400 * 500; t += 997) {
        tick = t;
        unsigned now = now_ms();
        assert(!t || now - before == 1994);
        before = now;
    }
    puts("PASS the clock runs evenly for 30 days");
    return 0;
}
