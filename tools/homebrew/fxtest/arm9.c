// fxtest - Step 4b: windows, colour effects, mosaic, special sprites
// (drawn on both screens), and the cartridge save chip.
// tests/test_nds.cpp knows what every checked pixel should be, and why.
//
// Top screen (engine A, mode 0):
//   BG0 (priority 1) all red, BG1 (priority 0) all green.
//   Colour effect: BG1 alpha-blended 8/16 + 8/16 over BG0 -> (15,15,0).
//   Window 0 (x 16-47, y 16-47): BG0 only        -> red
//   Window 1 (x 32-79, y 32-79): BG0+BG1, no fx  -> green (window 0 wins where they overlap)
//   Sprite window (16x16 at 120,16): BG1 only    -> green
//   Semi-transparent white sprite (160,16)       -> blends with the green below
//   Bitmap sprite (192,16), blue, alpha 8/16     -> blends with the green below
// Bottom screen (engine B, mode 0):
//   BG0 with 4x4 mosaic: tiles whose pixel (0,0) is white, the rest blue
//   BG1 all dark blue, brightened 8/16 towards white
//   8x8 sprite with 4x4 mosaic at (100,100): pixel (0,0) white, the rest red
#include <stdint.h>

#define REG32(a) (*(volatile uint32_t*)(a))
#define REG16(a) (*(volatile uint16_t*)(a))
#define REG8(a)  (*(volatile uint8_t*)(a))
#define RGB(r, g, b) (uint16_t)((r) | ((g) << 5) | ((b) << 10))

void* memset(void* d, int c, unsigned n) { uint8_t* p = d; while (n--) *p++ = (uint8_t)c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { uint8_t* p = d; const uint8_t* q = s; while (n--) *p++ = *q++; return d; }

static void fill16(uint32_t addr, uint16_t v, unsigned count) {
    volatile uint16_t* p = (volatile uint16_t*)addr;
    while (count--) *p++ = v;
}
static void put16(uint32_t addr, uint16_t v) { *(volatile uint16_t*)addr = v; }

#define BG_VRAM_A   0x06000000u
#define OBJ_VRAM_A  0x06400000u
#define BG_VRAM_B   0x06200000u
#define OBJ_VRAM_B  0x06600000u
#define PAL_BG_A    0x05000000u
#define PAL_OBJ_A   0x05000200u
#define PAL_BG_B    0x05000400u
#define PAL_OBJ_B   0x05000600u
#define OAM_A       0x07000000u
#define OAM_B       0x07000400u

#define OBJ(oam, n, a0, a1, a2) do { put16((oam) + (n) * 8, a0); put16((oam) + (n) * 8 + 2, a1); \
                                     put16((oam) + (n) * 8 + 4, a2); } while (0)

// ---------------------------------------------------------------------------
// Save chip (AUXSPI). Each byte sent returns one byte. Bit 6 of AUXSPICNT
// keeps the chip selected; the last byte of a command is sent without it.
// ---------------------------------------------------------------------------
#define AUXSPICNT  REG16(0x040001A0)
#define AUXSPIDATA REG16(0x040001A2)
#define SPI_ON     0xA000   // slot on + SPI mode
#define SPI_HOLD   0x0040

static uint8_t aux(uint8_t v, int last) {
    AUXSPICNT = last ? SPI_ON : SPI_ON | SPI_HOLD;
    AUXSPIDATA = v;
    while (AUXSPICNT & 0x80) {}          // busy
    return (uint8_t)AUXSPIDATA;
}
static void save_command(uint8_t cmd, uint32_t addr, const uint8_t* out, uint8_t* in, int n) {
    aux(cmd, 0);
    aux((uint8_t)(addr >> 16), 0); aux((uint8_t)(addr >> 8), 0); aux((uint8_t)addr, n == 0);
    for (int i = 0; i < n; i++) {
        uint8_t v = aux(out ? out[i] : 0, i == n - 1);
        if (in) in[i] = v;
    }
}

#define SAVE_RESULTS ((volatile uint32_t*)0x02300300)

static void test_save_chip(void) {
    static const uint8_t msg[4] = { 'H', 'I', '4', 'B' };
    uint8_t back[4] = { 0 };
    aux(0x06, 1);                                    // write enable
    aux(0x05, 0); SAVE_RESULTS[4] = aux(0, 1);       // status: 2 = write enabled
    save_command(0x0A, 0x000100, msg, 0, 4);         // page write "HI4B" at 0x100
    aux(0x05, 0); SAVE_RESULTS[1] = aux(0, 1);       // status: 0 = write enable switched off again
    save_command(0x03, 0x000100, 0, back, 4);        // read it back
    SAVE_RESULTS[0] = (back[0] == 'H' && back[1] == 'I' && back[2] == '4' && back[3] == 'B');
    aux(0x9F, 0);                                    // chip ID
    uint32_t id = aux(0, 0) << 16; id |= aux(0, 0) << 8; id |= aux(0, 1);
    SAVE_RESULTS[2] = id;
    save_command(0x0A, 0x000200, msg, 0, 4);         // no write enable first: ignored
    save_command(0x03, 0x000200, 0, back, 1);
    SAVE_RESULTS[3] = back[0];                       // still blank: 0xFF
}

int main(void) {
    REG16(0x04000304) = 0x8203;   // POWCNT1: both engines on, engine A on top
    REG8(0x04000240) = 0x81;      // VRAM A -> engine A backgrounds
    REG8(0x04000241) = 0x82;      // VRAM B -> engine A sprites
    REG8(0x04000242) = 0x84;      // VRAM C -> engine B backgrounds
    REG8(0x04000243) = 0x84;      // VRAM D -> engine B sprites

    // ================= engine A (top) =================
    put16(PAL_BG_A + 0, RGB(0, 0, 8));     // backdrop
    put16(PAL_BG_A + 2, RGB(31, 0, 0));    // 1 red
    put16(PAL_BG_A + 4, RGB(0, 31, 0));    // 2 green
    put16(PAL_OBJ_A + 2, RGB(31, 31, 31)); // sprite colour 1: white

    fill16(BG_VRAM_A, 0, 0x10000 / 2);
    fill16(BG_VRAM_A + 1 * 32, 0x1111, 16);              // tile 1: all red
    fill16(BG_VRAM_A + 2 * 32, 0x2222, 16);              // tile 2: all green
    fill16(BG_VRAM_A + 31 * 0x800, 1, 32 * 32);          // BG0 map: tile 1 everywhere
    fill16(BG_VRAM_A + 30 * 0x800, 2, 32 * 32);          // BG1 map: tile 2 everywhere
    REG16(0x04000008) = 0x1F01;   // BG0CNT: priority 1, screen base 31
    REG16(0x0400000A) = 0x1E00;   // BG1CNT: priority 0, screen base 30

    // Sprites: tiles 0-3 all colour 1 (a 16x16 in 1D mapping); an 8x8
    // bitmap (16-bit colours) at byte 0x400 = bitmap "tile" 8 with 1D
    // bitmap mapping (128 bytes per number).
    fill16(OBJ_VRAM_A, 0x1111, 4 * 16);
    fill16(OBJ_VRAM_A + 0x400, 0x8000 | RGB(0, 0, 31), 64);   // bit 15 = visible
    put16(OBJ_VRAM_A + 0x400 + (3 * 8 + 3) * 2, 0);          // pixel (3,3) see-through
    for (int i = 0; i < 128; i++) put16(OAM_A + i * 8, 0x0200);  // hide all
    OBJ(OAM_A, 0, 16 | (2 << 10), 120 | (1 << 14), 0);        // 16x16 window sprite at (120, 16)
    OBJ(OAM_A, 1, 16 | (1 << 10), 160, 0);                    // 8x8 semi-transparent at (160, 16)
    OBJ(OAM_A, 2, 16 | (3 << 10), 192, 8 | (7 << 12));        // 8x8 bitmap, alpha 7 (= 8/16), at (192, 16)

    REG16(0x04000040) = (16 << 8) | 48;   // WIN0H: x 16..47
    REG16(0x04000044) = (16 << 8) | 48;   // WIN0V: y 16..47
    REG16(0x04000042) = (32 << 8) | 80;   // WIN1H: x 32..79
    REG16(0x04000046) = (32 << 8) | 80;   // WIN1V: y 32..79
    REG16(0x04000048) = 0x0301;           // WININ: window 0 = BG0, window 1 = BG0+BG1
    REG16(0x0400004A) = 0x0233;           // WINOUT: outside = BG0+BG1+sprites+effects, sprite window = BG1
    REG16(0x04000050) = 0x0342;           // BLDCNT: BG1 over (BG0 or BG1), alpha blend
    REG16(0x04000052) = 0x0808;           // BLDALPHA: 8/16 + 8/16

    // mode 0, BG0+BG1+sprites, windows 0/1/sprite, 1D tile + 1D bitmap sprites
    REG32(0x04000000) = 0x0001F350;

    // ================= engine B (bottom) =================
    put16(PAL_BG_B + 0, RGB(0, 0, 0));
    put16(PAL_BG_B + 2, RGB(31, 31, 31));  // 1 white
    put16(PAL_BG_B + 4, RGB(0, 0, 31));    // 2 blue
    put16(PAL_BG_B + 6, RGB(0, 0, 16));    // 3 dark blue
    put16(PAL_OBJ_B + 2, RGB(31, 31, 31)); // sprite 1 white
    put16(PAL_OBJ_B + 4, RGB(31, 0, 0));   // sprite 2 red

    fill16(BG_VRAM_B, 0, 0x10000 / 2);
    fill16(BG_VRAM_B + 1 * 32, 0x2222, 16);              // tile 1: blue...
    put16(BG_VRAM_B + 1 * 32, 0x2221);                   // ...pixel (0,0) white
    fill16(BG_VRAM_B + 2 * 32, 0x3333, 16);              // tile 2: dark blue
    for (int ty = 0; ty < 4; ty++)                       // BG0: tile 1 in a 4x4-tile corner
        for (int tx = 0; tx < 4; tx++) put16(BG_VRAM_B + 31 * 0x800 + (ty * 32 + tx) * 2, 1);
    fill16(BG_VRAM_B + 30 * 0x800, 2, 32 * 32);          // BG1: tile 2 everywhere
    REG16(0x04001008) = 0x1F40;   // BG0CNT: priority 0, mosaic, screen base 31
    REG16(0x0400100A) = 0x1E01;   // BG1CNT: priority 1, screen base 30
    REG16(0x0400104C) = 0x3333;   // MOSAIC: BG 4x4, sprites 4x4
    REG16(0x04001050) = 0x0082;   // BLDCNT: BG1, brighten
    REG16(0x04001054) = 8;        // BLDY: 8/16

    fill16(OBJ_VRAM_B, 0x2222, 16);                      // sprite tile 0: red...
    put16(OBJ_VRAM_B, 0x2221);                           // ...pixel (0,0) white
    for (int i = 0; i < 128; i++) put16(OAM_B + i * 8, 0x0200);
    OBJ(OAM_B, 0, 100 | 0x1000, 100, 0);                 // 8x8 at (100,100), mosaic

    REG32(0x04001000) = 0x00011310;  // mode 0, BG0+BG1+sprites, 1D tiles

    test_save_chip();

    REG32(0x02300000) = 0x600DF00D;  // "scene ready"
    for (;;) {}
}
