// systest - ARM9 side. Runs one check per new piece of hardware and BIOS
// call, shows a square per test (green = pass, red = fail) and writes the
// results to RAM for the emulator's own test (tests/test_nds.cpp).
#include "common.h"
#include "testdata.h"   // made by build.py: ORIGINAL + its LZ77/RL/Huffman versions

#define DISPCNT_A  REG32(0x04000000)
#define VRAMCNT_A  REG8(0x04000240)
#define POWCNT1    REG16(0x04000304)
#define VRAM_A     ((volatile uint16_t*)0x06800000)
#define TM0CNT_L   REG16(0x04000100)
#define TM0CNT_H   REG16(0x04000102)
#define TM1CNT_L   REG16(0x04000104)
#define TM1CNT_H   REG16(0x04000106)
#define DMA3_SRC   REG32(0x040000D4)
#define DMA3_DST   REG32(0x040000D8)
#define DMA3_CNT   REG32(0x040000DC)
#define ROMCTRL    REG32(0x040001A4)
#define CARD_CMD   ((volatile uint8_t*)0x040001A8)
#define CARD_DATA  REG32(0x04100010)

#define DTCM_END   0x03004000u   // direct boot puts the 16 KB DTCM at 0x03000000
#define IRQ_HANDLER_PTR REG32(DTCM_END - 4)   // the BIOS calls the function stored here
#define BIOS_IRQ_FLAGS  REG32(DTCM_END - 8)   // ...and IntrWait checks this

#define RGB(r, g, b) (uint16_t)((r) | ((g) << 5) | ((b) << 10))

enum { T_VBLANK, T_HALT, T_DIV, T_SQRT, T_CPUSET, T_CRC16, T_LZ77, T_RL, T_HUFF,
       T_TIMER, T_DMA, T_IPCSYNC, T_FIFO, T_CART_CPU, T_CART_DMA, T_CHIPID, T_ARM7_IRQ, T_COUNT };

void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d; }

static volatile uint32_t vblanks;
static uint8_t buffer[2048] __attribute__((aligned(4)));

// Our interrupt handler: acknowledge, and tell the BIOS what happened.
static void irq_handler(void) {
    uint32_t flags = IE & IF;
    IF = flags;                 // writing 1s acknowledges them
    BIOS_IRQ_FLAGS |= flags;    // for IntrWait / VBlankIntrWait
    if (flags & IRQ_VBLANK) vblanks++;
}

static void show(int test, int pass) {
    RESULTS[test] = pass ? 1 : 2;
    int x0 = 8 + (test % 8) * 30, y0 = 40 + (test / 8) * 30;
    uint16_t c = pass ? RGB(4, 28, 8) : RGB(31, 4, 4);
    for (int y = y0; y < y0 + 24; y++)
        for (int x = x0; x < x0 + 24; x++) VRAM_A[y * 256 + x] = c;
}

static int same(const void* a, const void* b, unsigned n) {
    const uint8_t *p = a, *q = b;
    for (unsigned i = 0; i < n; i++) if (p[i] != q[i]) return 0;
    return 1;
}

static int bios_div(int a, int b, int* rem, int* absq) {
    register int r0 __asm__("r0") = a;
    register int r1 __asm__("r1") = b;
    register int r3 __asm__("r3");
    __asm__ volatile("svc #9" : "+r"(r0), "+r"(r1), "=r"(r3) : : "r2");
    *rem = r1; *absq = r3;
    return r0;
}
static uint32_t bios_sqrt(uint32_t v) {
    register uint32_t r0 __asm__("r0") = v;
    __asm__ volatile("svc #13" : "+r"(r0) : : "r1", "r2", "r3");
    return r0;
}
static void bios_call3(int which, const void* src, void* dst, uint32_t arg) {
    register uint32_t r0 __asm__("r0") = (uint32_t)src;
    register uint32_t r1 __asm__("r1") = (uint32_t)dst;
    register uint32_t r2 __asm__("r2") = arg;
    switch (which) {  // the SVC number has to be a constant in the instruction
    case 0x0B: __asm__ volatile("svc #0x0B" : "+r"(r0), "+r"(r1), "+r"(r2) : : "r3", "memory"); break;
    case 0x0C: __asm__ volatile("svc #0x0C" : "+r"(r0), "+r"(r1), "+r"(r2) : : "r3", "memory"); break;
    case 0x11: __asm__ volatile("svc #0x11" : "+r"(r0), "+r"(r1), "+r"(r2) : : "r3", "memory"); break;
    case 0x14: __asm__ volatile("svc #0x14" : "+r"(r0), "+r"(r1), "+r"(r2) : : "r3", "memory"); break;
    case 0x13: __asm__ volatile("svc #0x13" : "+r"(r0), "+r"(r1), "+r"(r2) : : "r3", "memory"); break;
    }
}
static uint32_t bios_crc16(uint32_t start, const void* p, uint32_t len) {
    register uint32_t r0 __asm__("r0") = start;
    register uint32_t r1 __asm__("r1") = (uint32_t)p;
    register uint32_t r2 __asm__("r2") = len;
    __asm__ volatile("svc #0x0E" : "+r"(r0), "+r"(r1), "+r"(r2) : : "r3");
    return r0 & 0xFFFF;
}

// Send a cartridge command; returns once the transfer has started.
static void card_command(uint8_t cmd, uint32_t addr, uint32_t block_code) {
    CARD_CMD[0] = cmd;
    CARD_CMD[1] = (uint8_t)(addr >> 24); CARD_CMD[2] = (uint8_t)(addr >> 16);
    CARD_CMD[3] = (uint8_t)(addr >> 8);  CARD_CMD[4] = (uint8_t)addr;
    CARD_CMD[5] = CARD_CMD[6] = CARD_CMD[7] = 0;
    ROMCTRL = 0x80000000u | (block_code << 24);
}

static int cart_pattern_ok(const uint8_t* p, uint32_t rom_addr, uint32_t n) {
    for (uint32_t i = 0; i < n; i++)
        if (p[i] != (uint8_t)(((rom_addr - 0x8000 + i) * 7 + 3) & 0xFF)) return 0;
    return 1;
}

int main(void) {
    POWCNT1 = 0x8203;
    VRAMCNT_A = 0x80;
    DISPCNT_A = 0x00020000;   // show VRAM bank A as a bitmap
    for (int i = 0; i < 256 * 192; i++) VRAM_A[i] = RGB(3, 3, 6);
    for (int t = 0; t < T_COUNT; t++) {   // grey = not run yet
        int x0 = 8 + (t % 8) * 30, y0 = 40 + (t / 8) * 30;
        for (int y = y0; y < y0 + 24; y++) for (int x = x0; x < x0 + 24; x++) VRAM_A[y * 256 + x] = RGB(12, 12, 12);
    }

    // --- interrupts ---
    IRQ_HANDLER_PTR = (uint32_t)irq_handler;
    DISPSTAT = 1 << 3;               // VBlank interrupt on
    IE = IRQ_VBLANK;
    IME = 1;

    for (int i = 0; i < 3; i++) bios_vblank_wait();
    show(T_VBLANK, vblanks >= 3 && VCOUNT >= 192 && VCOUNT < 200);

    uint32_t before = vblanks;
    __asm__ volatile("svc #6" : : : "r0", "r1", "r2", "r3", "memory");   // Halt
    show(T_HALT, vblanks == before + 1);

    // --- BIOS maths and memory ---
    int rem, absq;
    int q = bios_div(-7, 2, &rem, &absq);
    show(T_DIV, q == -3 && rem == -1 && absq == 3);
    show(T_SQRT, bios_sqrt(1000000) == 1000 && bios_sqrt(0xFFFFFFFFu) == 65535 && bios_sqrt(15) == 3);

    static uint32_t fill_value = 0xA5A5A5A5u;
    bios_call3(0x0C, &fill_value, buffer, 256 | (1u << 24));            // CpuFastSet fill 256 words
    int ok = 1;
    for (int i = 0; i < 1024; i++) if (buffer[i] != 0xA5) ok = 0;
    bios_call3(0x0B, ORIGINAL, buffer, (ORIGINAL_SIZE / 4) | (1u << 26)); // CpuSet copy, 32-bit
    show(T_CPUSET, ok && same(buffer, ORIGINAL, ORIGINAL_SIZE));

    show(T_CRC16, bios_crc16(0xFFFF, (void*)0x027FFE00, 0x15E) == REG16(0x027FFE00 + 0x15E));

    memset(buffer, 0, sizeof buffer);
    bios_call3(0x11, LZ77_DATA, buffer, 0);
    show(T_LZ77, same(buffer, ORIGINAL, ORIGINAL_SIZE));
    memset(buffer, 0, sizeof buffer);
    bios_call3(0x14, RL_DATA, buffer, 0);
    show(T_RL, same(buffer, ORIGINAL, ORIGINAL_SIZE));
    memset(buffer, 0, sizeof buffer);
    bios_call3(0x13, HUFF_DATA, buffer, 0);
    show(T_HUFF, same(buffer, ORIGINAL, ORIGINAL_SIZE));

    // --- timers: timer 0 overflows every 256 cycles, timer 1 counts the overflows ---
    TM1CNT_L = 0; TM1CNT_H = 0x84;           // start, count-up
    TM0CNT_L = 0xFF00; TM0CNT_H = 0xC0;      // start, IRQ, prescaler 1
    IE |= IRQ_TIMER0;
    bios_intr_wait(1, IRQ_TIMER0);
    for (int i = 0; i < 2; i++) bios_vblank_wait();
    uint16_t overflows = TM1CNT_L;
    TM0CNT_H = 0; TM1CNT_H = 0;
    IE &= ~IRQ_TIMER0;
    // ~2 frames = ~1.1M cycles = ~4300 overflows; accept a wide range
    show(T_TIMER, overflows > 1000 && overflows < 9000);

    // --- DMA: copy 256 words, then fill with a fixed source ---
    memset(buffer, 0, sizeof buffer);
    DMA3_SRC = (uint32_t)ORIGINAL; DMA3_DST = (uint32_t)buffer;
    DMA3_CNT = 0x84000000u | (ORIGINAL_SIZE / 4);   // enable, 32-bit, start now
    ok = same(buffer, ORIGINAL, ORIGINAL_SIZE);
    DMA3_SRC = (uint32_t)&fill_value; DMA3_DST = (uint32_t)buffer;
    DMA3_CNT = 0x85000000u | 16;                    // + source fixed
    for (int i = 0; i < 64; i++) if (buffer[i] != 0xA5) ok = 0;
    show(T_DMA, ok && buffer[64] == ORIGINAL[64]);

    // --- IPC: say 5 through IPCSYNC, the ARM7 answers 6 ---
    IPCSYNC = 5 << 8;
    ok = 0;
    for (int i = 0; i < 30 && !ok; i++) { bios_vblank_wait(); ok = (IPCSYNC & 0xF) == 6; }
    show(T_IPCSYNC, ok);

    // --- IPC FIFO: send 8 words, the ARM7 sends back each one doubled ---
    IPCFIFOCNT = 0x8000 | 0x0400 | 0x0008;   // enable, IRQ when we receive, clear
    IE |= IRQ_FIFO_RECV;
    for (uint32_t i = 0; i < 8; i++) IPCFIFOSEND = 0x1000 + i;
    ok = 1;
    for (uint32_t i = 0; i < 8; i++) {
        while (IPCFIFOCNT & 0x0100) bios_intr_wait(1, IRQ_FIFO_RECV);   // sleep until a word arrives
        if (IPCFIFORECV != 2 * (0x1000 + i)) ok = 0;
    }
    show(T_FIFO, ok && !(IPCFIFOCNT & 0x4000));

    // --- cartridge: read 0x200 bytes from ROM address 0x8000, by polling ---
    card_command(0xB7, 0x8000, 1);
    uint32_t* words = (uint32_t*)buffer;
    int n = 0;
    while (ROMCTRL & 0x80000000u)
        if (ROMCTRL & 0x00800000u) words[n++] = CARD_DATA;
    show(T_CART_CPU, n == 128 && cart_pattern_ok(buffer, 0x8000, 0x200));

    // --- cartridge by DMA (as games do): DMA3 in "cartridge" mode, 1 word per ready ---
    memset(buffer, 0, sizeof buffer);
    DMA3_SRC = 0x04100010; DMA3_DST = (uint32_t)buffer;
    DMA3_CNT = 0x80000000u | (5u << 27) | (1u << 26) | (2u << 23) | (1u << 25) | 1;  // cart, 32-bit, src fixed, repeat
    card_command(0xB7, 0x8200, 1);
    while (ROMCTRL & 0x80000000u) {}
    DMA3_CNT = 0;
    show(T_CART_DMA, cart_pattern_ok(buffer, 0x8200, 0x200));

    card_command(0xB8, 0, 7);                // chip ID: 4 bytes
    while (!(ROMCTRL & 0x00800000u)) {}
    show(T_CHIPID, CARD_DATA == 0x00001FC2);

    show(T_ARM7_IRQ, ARM7_VBLANKS > 5 && ARM7_FIFO_SEEN == 8);

    RESULTS[31] = 0xD0D0D0D0u;   // "all done"
    for (;;) bios_vblank_wait();
}
