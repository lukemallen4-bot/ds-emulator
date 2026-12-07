// synctest - ARM9 side: echo whatever number the ARM7 shows on IPCSYNC
// until it reaches 0.
#include <stdint.h>
#define REG16(a) (*(volatile uint16_t*)(a))
#define REG32(a) (*(volatile uint32_t*)(a))
#define IPCSYNC REG16(0x04000180)

void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d; }

int main(void) {
    REG32(0x02300408) = 0;
    for (;;) {
        uint32_t c = IPCSYNC & 0xF;
        IPCSYNC = (uint16_t)(c << 8);
        if (REG32(0x02300400) == 0x5EC0D0E7) break;
        REG32(0x02300408)++;
    }
    for (;;) {}
}
