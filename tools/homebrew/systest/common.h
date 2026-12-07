// Shared by the systest ARM9 and ARM7 programs.
#pragma once
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t*)(a))
#define REG16(a) (*(volatile uint16_t*)(a))
#define REG8(a)  (*(volatile uint8_t*)(a))

#define DISPSTAT    REG16(0x04000004)
#define VCOUNT      REG16(0x04000006)
#define IPCSYNC     REG16(0x04000180)
#define IPCFIFOCNT  REG16(0x04000184)
#define IPCFIFOSEND REG32(0x04000188)
#define IPCFIFORECV REG32(0x04100000)
#define IME         REG32(0x04000208)
#define IE          REG32(0x04000210)
#define IF          REG32(0x04000214)

#define IRQ_VBLANK   (1u << 0)
#define IRQ_TIMER0   (1u << 3)
#define IRQ_IPCSYNC  (1u << 16)
#define IRQ_FIFO_RECV (1u << 18)

// Results live in main RAM, where the emulator's C++ test reads them.
#define RESULTS       ((volatile uint32_t*)0x02300100)  // ARM9 test results: 1 = pass
#define ARM7_VBLANKS  REG32(0x02300080)                  // ARM7's VBlank IRQ count
#define ARM7_FIFO_SEEN REG32(0x02300084)                 // words the ARM7 answered

void* memset(void* d, int c, unsigned n);
void* memcpy(void* d, const void* s, unsigned n);

// BIOS calls. "svc N" (a.k.a. SWI) jumps into the BIOS; arguments in r0-r3.
static inline void bios_intr_wait(uint32_t discard, uint32_t mask) {
    register uint32_t r0 __asm__("r0") = discard;
    register uint32_t r1 __asm__("r1") = mask;
    __asm__ volatile("svc #4" : "+r"(r0), "+r"(r1) : : "r2", "r3", "memory");
}
static inline void bios_vblank_wait(void) {
    __asm__ volatile("svc #5" : : : "r0", "r1", "r2", "r3", "memory");
}
