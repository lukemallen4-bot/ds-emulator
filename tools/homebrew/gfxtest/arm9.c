// gfxtest - draws a fixed scene with both 2D engines, so the emulator's
// renderer can be checked pixel by pixel (tests/test_nds.cpp knows what
// every checked pixel should be, and why).
//
// Top screen (engine A, mode 0):
//   BG0 (priority 1): 16-colour tiles - plain, flipped, second palette
//   BG1 (priority 0): a 256-colour tile, scrolled 4 pixels left
//   sprites: 16x16, flipped 8x8, one behind BG0, one off the left edge,
//            one affine (rotation/scale hardware, identity matrix, double size)
// Bottom screen (engine B, mode 5):
//   BG3: 256x256 direct-colour bitmap, zoomed 2x, one see-through pixel;
//   master brightness: halfway to black
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t*)(a))
#define REG16(a) (*(volatile uint16_t*)(a))
#define REG8(a)  (*(volatile uint8_t*)(a))
#define RGB(r, g, b) (uint16_t)((r) | ((g) << 5) | ((b) << 10))

void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d; }

// VRAM, palettes and OAM ignore 8-bit writes, so everything goes 16 bits at a time.
static void fill16(uint32_t addr, uint16_t v, unsigned count) {
    volatile uint16_t* p = (volatile uint16_t*)addr;
    while (count--) *p++ = v;
}
static void put16(uint32_t addr, uint16_t v) { *(volatile uint16_t*)addr = v; }

#define BG_VRAM_A   0x06000000u
#define OBJ_VRAM_A  0x06400000u
#define BG_VRAM_B   0x06200000u
#define PAL_BG_A    0x05000000u
#define PAL_OBJ_A   0x05000200u
#define PAL_BG_B    0x05000400u
#define OAM_A       0x07000000u

int main(void) {
    REG16(0x04000304) = 0x8203;   // POWCNT1: both engines on, engine A on top
    REG8(0x04000240) = 0x81;      // VRAM A -> engine A backgrounds
    REG8(0x04000241) = 0x82;      // VRAM B -> engine A sprites
    REG8(0x04000242) = 0x84;      // VRAM C -> engine B backgrounds

    // ---- engine A ----
    put16(PAL_BG_A + 0, RGB(2, 2, 2));     // backdrop
    put16(PAL_BG_A + 2, RGB(31, 0, 0));    // 1 red
    put16(PAL_BG_A + 4, RGB(0, 31, 0));    // 2 green
    put16(PAL_BG_A + 6, RGB(0, 0, 31));    // 3 blue
    put16(PAL_BG_A + 17 * 2, RGB(31, 31, 0));  // palette 1, colour 1: yellow
    put16(PAL_OBJ_A + 2, RGB(31, 31, 31)); // sprite colour 1: white
    put16(PAL_OBJ_A + 4, RGB(31, 0, 31));  // sprite colour 2: magenta

    fill16(BG_VRAM_A, 0, 0x10000 / 2);
    // 16-colour tiles (4 bits per pixel, 32 bytes each) at char base 0
    fill16(BG_VRAM_A + 1 * 32, 0x1111, 16);                     // tile 1: all colour 1
    for (int row = 0; row < 8; row++) put16(BG_VRAM_A + 2 * 32 + row * 4, 0x2222);  // tile 2: left half colour 2
    put16(BG_VRAM_A + 3 * 32, 0x0003);                          // tile 3: just pixel (0,0), colour 3
    // 256-colour tile (8 bits per pixel, 64 bytes) at char base 1 (0x4000)
    fill16(BG_VRAM_A + 0x4000 + 1 * 64, 0x0303, 32);            // tile 1: all colour 3
    // BG0 map at screen base 31 (0xF800): 32x32 entries
    const uint32_t map0 = BG_VRAM_A + 31 * 0x800, map1 = BG_VRAM_A + 30 * 0x800;
    put16(map0 + (0 * 32 + 0) * 2, 1);                          // row 0, col 0: tile 1
    put16(map0 + (1 * 32 + 2) * 2, 2 | 0x400);                  // row 1, col 2: tile 2, flipped left-right
    put16(map0 + (2 * 32 + 0) * 2, 3 | 0xC00);                  // row 2, col 0: tile 3, flipped both ways
    put16(map0 + (3 * 32 + 1) * 2, 1 | (1 << 12));              // row 3, col 1: tile 1, palette 1
    put16(map0 + (5 * 32 + 5) * 2, 1);                          // row 5, col 5: tile 1 (under BG1)
    put16(map1 + (5 * 32 + 5) * 2, 1);                          // BG1 row 5, col 5: 256-colour tile 1

    REG16(0x04000008) = 0x1F01;   // BG0CNT: priority 1, char base 0, screen base 31, 16 colours
    REG16(0x0400000A) = 0x1E84;   // BG1CNT: priority 0, char base 1, 256 colours, screen base 30
    REG16(0x04000014) = 4;        // BG1HOFS: scroll 4 pixels

    // sprite tiles (1D mapping): tiles 0-3 all colour 1; tile 4: pixel (0,0) colour 2
    fill16(OBJ_VRAM_A, 0x1111, 4 * 16);
    put16(OBJ_VRAM_A + 4 * 32, 0x0002);
    for (int i = 0; i < 128; i++) put16(OAM_A + i * 8, 0x0200);  // hide all sprites
    #define OBJ(n, a0, a1, a2) do { put16(OAM_A + (n) * 8, a0); put16(OAM_A + (n) * 8 + 2, a1); put16(OAM_A + (n) * 8 + 4, a2); } while (0)
    OBJ(0, 50, 100 | (1 << 14), 0);             // 16x16 white at (100, 50)
    OBJ(1, 100, 200 | 0x1000, 4);               // 8x8, flipped left-right, at (200, 100)
    OBJ(2, 0, 0, 0 | (2 << 10));                // 8x8 white at (0, 0), priority 2: behind BG0
    OBJ(3, 150, 0x1FC, 0);                      // 8x8 white at x = -4: half off-screen
    OBJ(4, 120 | 0x300, 40 | (0 << 9), 0);      // affine, double size, 8x8, parameter group 0
    put16(OAM_A + 6, 0x100); put16(OAM_A + 14, 0); put16(OAM_A + 22, 0); put16(OAM_A + 30, 0x100);  // identity

    REG32(0x04000000) = 0x00011310;  // DISPCNT A: normal display, mode 0, BG0+BG1+sprites, 1D sprite tiles

    // ---- engine B ----
    put16(PAL_BG_B, RGB(0, 0, 10));                 // backdrop
    for (int y = 0; y < 256; y++)                   // direct-colour bitmap; bit 15 = visible
        for (int x = 0; x < 256; x++)
            put16(BG_VRAM_B + (y * 256 + x) * 2, 0x8000 | RGB(x >> 3, y >> 3, 16));
    put16(BG_VRAM_B + (10 * 256 + 10) * 2, 0);      // one see-through pixel at (10, 10)
    REG16(0x0400100E) = 0x4084;     // BG3CNT: bitmap, direct colour, 256x256, base 0
    REG16(0x04001030) = 0x80;       // BG3PA: 0.5 texels per pixel = zoom 2x
    REG16(0x04001032) = 0;
    REG16(0x04001034) = 0;
    REG16(0x04001036) = 0x80;       // BG3PD
    REG32(0x04001038) = 0;          // BG3X
    REG32(0x0400103C) = 0;          // BG3Y
    REG16(0x0400106C) = (2 << 14) | 8;   // master brightness: down, 8/16
    REG32(0x04001000) = 0x00010805; // DISPCNT B: normal, mode 5, BG3

    REG32(0x02300000) = 0x600DF00D;  // "scene ready"
    for (;;) {}
}
