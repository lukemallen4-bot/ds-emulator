// systest - ARM7 side: count VBlanks by interrupt, answer the ARM9 over
// IPCSYNC (5 -> 6) and the FIFO (each word sent back doubled).
#include "common.h"

#define IRQ_HANDLER_PTR REG32(0x0380FFFC)   // the BIOS calls the function stored here
#define BIOS_IRQ_FLAGS  REG32(0x0380FFF8)   // ...and IntrWait checks this

void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d; }

// The ARM7's BIOS jumps to the handler with a plain "ldr pc", which can't
// switch to Thumb on this older CPU - so the handler must be ARM code.
__attribute__((target("arm"))) static void irq_handler(void) {
    uint32_t flags = IE & IF;
    IF = flags;
    BIOS_IRQ_FLAGS |= flags;
    if (flags & IRQ_VBLANK) ARM7_VBLANKS++;
}

int main(void) {
    ARM7_VBLANKS = 0;
    ARM7_FIFO_SEEN = 0;
    IRQ_HANDLER_PTR = (uint32_t)irq_handler;
    DISPSTAT = 1 << 3;
    IPCFIFOCNT = 0x8000 | 0x0400;   // FIFO on, IRQ when a word arrives
    IE = IRQ_VBLANK | IRQ_FIFO_RECV;
    IME = 1;

    for (;;) {
        bios_intr_wait(1, IRQ_VBLANK | IRQ_FIFO_RECV);
        if ((IPCSYNC & 0xF) == 5) IPCSYNC = 6 << 8;
        while (!(IPCFIFOCNT & 0x0100)) {          // receive FIFO not empty
            uint32_t v = IPCFIFORECV;
            IPCFIFOSEND = v * 2;
            ARM7_FIFO_SEEN++;
        }
    }
}
