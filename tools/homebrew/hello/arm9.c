// "Hello DS" - our own tiny DS program, used to test the emulator.
// ARM9 side: draws on the top screen using the simplest display mode
// ("VRAM display": the screen shows VRAM bank A as a 256x192 bitmap).
//
//   D-pad     move the square
//   A B L R   change its colour        Start / Select  white / magenta
//   The bar at the top grows with a counter the ARM7 updates - so if it
//   moves, both CPUs are running and sharing main RAM.
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t*)(a))
#define REG16(a) (*(volatile uint16_t*)(a))
#define REG8(a)  (*(volatile uint8_t*)(a))

#define DISPCNT_A  REG32(0x04000000)  // display control, engine A
#define DISPCNT_B  REG32(0x04001000)  // display control, engine B
#define VCOUNT     REG16(0x04000006)  // which scanline is being drawn
#define KEYINPUT   REG16(0x04000130)  // buttons (0 = pressed)
#define VRAMCNT_A  REG8(0x04000240)   // VRAM bank A control
#define POWCNT1    REG16(0x04000304)  // power to the screens / engines
#define VRAM_A     ((volatile uint16_t*)0x06800000)
#define ARM7_COUNTER (*(volatile uint32_t*)0x02300000)  // written by the ARM7

#define RGB(r, g, b) (uint16_t)((r) | ((g) << 5) | ((b) << 10))  // 0-31 each

enum { KEY_A = 1, KEY_B = 2, KEY_SELECT = 4, KEY_START = 8, KEY_RIGHT = 16,
       KEY_LEFT = 32, KEY_UP = 64, KEY_DOWN = 128, KEY_R = 256, KEY_L = 512 };

enum { SIZE = 16, BAR_Y = 4, BAR_H = 6 };

// The compiler may turn loops into calls to these, and there's no C library.
void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) {
    uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d;
}

static void wait_vblank(void) {
    while (VCOUNT >= 192) {}  // wait until the current VBlank is over...
    while (VCOUNT < 192) {}   // ...then for the next one to start
}

// Note: the ARM has no divide instruction, so "y * 31 / 191" would need a
// library routine. Multiply-and-shift does the same job: y * 21 / 128.
static uint16_t background(int x, int y) {
    return RGB(x >> 3, (y * 21) >> 7, 12);
}

static void plot(int x, int y, uint16_t c) { VRAM_A[y * 256 + x] = c; }

static void draw_square(int x0, int y0, uint16_t colour) {
    for (int y = y0; y < y0 + SIZE; y++)
        for (int x = x0; x < x0 + SIZE; x++)
            plot(x, y, colour);
}

static void erase_square(int x0, int y0) {
    for (int y = y0; y < y0 + SIZE; y++)
        for (int x = x0; x < x0 + SIZE; x++)
            plot(x, y, background(x, y));
}

int main(void) {
    POWCNT1 = 0x8203;         // screens on, both engines on, engine A on the top screen
    VRAMCNT_A = 0x80;         // bank A: enabled, mapped for the CPU ("LCDC")
    DISPCNT_A = 0x00020000;   // engine A: display mode 2 = show bank A as a bitmap
    DISPCNT_B = 0x00010000;   // engine B: normal mode, nothing enabled = black

    for (int y = 0; y < 192; y++)
        for (int x = 0; x < 256; x++)
            plot(x, y, background(x, y));

    int x = 120, y = 88;
    uint16_t colour = RGB(31, 31, 31);
    for (;;) {
        wait_vblank();
        unsigned keys = ~KEYINPUT & 0x3FF;

        erase_square(x, y);
        if ((keys & KEY_LEFT) && x > 0) x -= 2;
        if ((keys & KEY_RIGHT) && x < 256 - SIZE) x += 2;
        if ((keys & KEY_UP) && y > BAR_Y + BAR_H + 2) y -= 2;
        if ((keys & KEY_DOWN) && y < 192 - SIZE) y += 2;
        if (keys & KEY_A) colour = RGB(31, 0, 0);
        if (keys & KEY_B) colour = RGB(0, 31, 0);
        if (keys & KEY_L) colour = RGB(31, 31, 0);
        if (keys & KEY_R) colour = RGB(0, 31, 31);
        if (keys & KEY_START) colour = RGB(31, 31, 31);
        if (keys & KEY_SELECT) colour = RGB(31, 0, 31);
        draw_square(x, y, colour);

        // The ARM7's counter, as a bar that fills and restarts.
        int width = (int)(ARM7_COUNTER % 256);
        for (int by = BAR_Y; by < BAR_Y + BAR_H; by++)
            for (int bx = 0; bx < 256; bx++)
                plot(bx, by, bx < width ? RGB(31, 31, 31) : RGB(4, 4, 6));
    }
}
