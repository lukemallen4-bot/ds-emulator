// synctest - ARM7 side of the start-up handshake NitroSDK games do (this is
// the loop Pokemon Platinum's ARM7 runs, rebuilt from its machine code):
// count 8 -> 0 on IPCSYNC, waiting a moment after each number with the
// BIOS's WaitByLoop, and starting over whenever the ARM9 hasn't echoed it.
#include <stdint.h>
#define REG16(a) (*(volatile uint16_t*)(a))
#define REG32(a) (*(volatile uint32_t*)(a))
#define IPCSYNC REG16(0x04000180)

void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d; }

static void wait_by_loop(uint32_t count) {   // BIOS: about 4 cycles per count
    register uint32_t r0 __asm__("r0") = count;
    __asm__ volatile("svc #3" : "+r"(r0) : : "r1", "r2", "r3", "memory");
}

int main(void) {
    uint32_t restarts = 0;
    for (int v = 8; v >= 0; v--) {
        IPCSYNC = (uint16_t)(v << 8);
        wait_by_loop(1000 / 4);
        if ((IPCSYNC & 0xF) != v) { v = 8 + 1; restarts++; }   // (+1: the loop's v-- comes next)
        REG32(0x02300404) = restarts;
    }
    REG32(0x02300400) = 0x5EC0D0E7;   // handshake done
    for (;;) {}
}
