// "Hello DS" - ARM7 side. The ARM7 can't draw, so it does a small job the
// ARM9 can show: count frames into main RAM, which both CPUs can see.
#include <stdint.h>

#define VCOUNT (*(volatile uint16_t*)0x04000006)
#define COUNTER (*(volatile uint32_t*)0x02300000)

int main(void) {
    COUNTER = 0;
    for (;;) {
        while (VCOUNT != 192) {}  // wait for VBlank to start
        COUNTER = COUNTER + 1;
        while (VCOUNT == 192) {}
    }
}
