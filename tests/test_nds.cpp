// DS system tests: the memory map, then booting our own homebrew ROMs
// (tools/homebrew/*.nds) with no window - checking the pixels they draw and
// the results they leave in RAM. Plus the save chip, driven directly.

#include "check.h"
#include "ds/nds.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>

using namespace ds;

namespace {

std::vector<uint8_t> read_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), {});
}

uint32_t rgb(uint32_t r5, uint32_t g5, uint32_t b5) {  // same 5->8 bit expansion as the emulator
    auto x = [](uint32_t v) { return (v << 3) | (v >> 2); };
    return 0xFF000000u | (x(r5) << 16) | (x(g5) << 8) | x(b5);
}

void test_memory_map() {
    std::printf("[DS memory map]\n");
    auto nds = std::make_unique<Nds>();  // ~5 MB of RAM: keep it off the stack
    Nds& d = *nds;

    // Main RAM: shared by both CPUs, 4 MB mirrored.
    d.write9<uint32_t>(0x02000100, 0xAABBCCDD);
    CHECK(d.read9<uint32_t>(0x02400100) == 0xAABBCCDD);  // mirror
    CHECK(d.read7<uint32_t>(0x02000100) == 0xAABBCCDD);  // ARM7 sees it too
    CHECK(d.read9<uint8_t>(0x02000101) == 0xCC);         // little-endian

    // Shared WRAM split by WRAMCNT.
    d.write9<uint8_t>(0x04000247, 0);                    // all to the ARM9
    d.write9<uint32_t>(0x03000000, 0x11111111);
    d.write9<uint32_t>(0x03004000, 0x22222222);
    d.write7<uint32_t>(0x03800000, 0x77777777);          // ARM7's own WRAM
    CHECK(d.read7<uint32_t>(0x03000000) == 0x77777777);  // ARM7 has none: its WRAM shows instead
    d.write9<uint8_t>(0x04000247, 3);                    // all to the ARM7
    CHECK(d.read7<uint32_t>(0x03000000) == 0x11111111);
    CHECK(d.read9<uint32_t>(0x03000000) == 0);           // ARM9 sees nothing
    CHECK(d.read7<uint8_t>(0x04000241) == 3);            // WRAMSTAT
    d.write9<uint8_t>(0x04000247, 1);                    // ARM9 2nd half, ARM7 1st half
    CHECK(d.read9<uint32_t>(0x03000000) == 0x22222222);
    CHECK(d.read7<uint32_t>(0x03000000) == 0x11111111);
    d.write9<uint8_t>(0x04000247, 2);                    // ARM9 1st half, ARM7 2nd half
    CHECK(d.read9<uint32_t>(0x03000000) == 0x11111111);
    CHECK(d.read7<uint32_t>(0x03000000) == 0x22222222);

    // ITCM / DTCM, placed by CP15.
    d.arm9.cp15.write(9, 1, 0, 0x0300000A);              // DTCM: 16 KB at 0x03000000
    d.arm9.cp15.write(9, 1, 1, 0x00000020);              // ITCM: 32 MB area (32 KB mirrored)
    d.arm9.cp15.write(1, 0, 0, d.arm9.cp15.control | (1u << 16) | (1u << 18));
    d.write9<uint32_t>(0x00001000, 0x12345678);
    CHECK(d.read9<uint32_t>(0x00009000) == 0x12345678);  // ITCM mirrors every 32 KB
    d.write9<uint32_t>(0x03000010, 0xDEC0DE00);
    CHECK(d.read9<uint32_t>(0x03000010) == 0xDEC0DE00);  // DTCM covers shared WRAM...
    CHECK(d.read7<uint32_t>(0x03000010) != 0xDEC0DE00);  // ...and the ARM7 can't see it

    // VRAM: invisible until the bank is switched on.
    d.write9<uint16_t>(0x06800000, 0x1234);
    CHECK(d.read9<uint16_t>(0x06800000) == 0);
    d.write9<uint8_t>(0x04000240, 0x80);                 // VRAMCNT_A: on, LCDC
    d.write9<uint8_t>(0x04000241, 0x80);                 // VRAMCNT_B
    d.write9<uint16_t>(0x06800000, 0x1234);
    d.write9<uint16_t>(0x06820000, 0x5678);
    CHECK(d.read9<uint16_t>(0x06800000) == 0x1234);
    CHECK(d.read9<uint16_t>(0x06820000) == 0x5678);      // bank B follows bank A
    d.write9<uint8_t>(0x06800004, 0xFF);                 // 8-bit writes to VRAM are ignored
    CHECK(d.read9<uint16_t>(0x06800004) == 0);
    CHECK(d.read9<uint8_t>(0x04000240) == 0x80);

    // Buttons (0 = pressed on the hardware).
    d.set_keys(KeyA | KeyUp);
    CHECK(d.read9<uint16_t>(0x04000130) == (~(KeyA | KeyUp) & 0x3FF));
    d.set_keys(KeyX);
    CHECK((d.read7<uint16_t>(0x04000136) & 1) == 0);    // X is only readable by the ARM7
    CHECK((d.read7<uint16_t>(0x04000136) & 2) == 2);

    // Maths unit: the hardware divider and square root.
    d.write9<uint16_t>(0x04000280, 0);                   // 32 / 32 bit
    d.write9<uint32_t>(0x04000290, uint32_t(-100));
    d.write9<uint32_t>(0x04000298, 7);
    CHECK(int32_t(d.read9<uint32_t>(0x040002A0)) == -14);  // C-style: rounds towards 0
    CHECK(int32_t(d.read9<uint32_t>(0x040002A8)) == -2);
    d.write9<uint16_t>(0x04000280, 1);                   // 64 / 32 bit
    d.write9<uint32_t>(0x04000290, 0); d.write9<uint32_t>(0x04000294, 1);   // 2^32
    d.write9<uint32_t>(0x04000298, 3); d.write9<uint32_t>(0x0400029C, 0);
    CHECK(d.read9<uint32_t>(0x040002A0) == 0x55555555 && d.read9<uint32_t>(0x040002A4) == 0);
    CHECK(d.read9<uint32_t>(0x040002A8) == 1);
    d.write9<uint32_t>(0x04000298, 0);                   // divide by zero
    CHECK((d.read9<uint16_t>(0x04000280) & 0x4000) != 0);
    CHECK(d.read9<uint32_t>(0x040002A8) == 0 && d.read9<uint32_t>(0x040002AC) == 1);  // remainder = numerator
    d.write9<uint16_t>(0x040002B0, 0);                   // 32-bit square root
    d.write9<uint32_t>(0x040002B8, 1000000);
    CHECK(d.read9<uint32_t>(0x040002B4) == 1000);
    d.write9<uint32_t>(0x040002B8, 99);
    CHECK(d.read9<uint32_t>(0x040002B4) == 9);           // rounds down
    d.write9<uint16_t>(0x040002B0, 1);                   // 64-bit
    d.write9<uint32_t>(0x040002B8, 0xFFFFFFFF); d.write9<uint32_t>(0x040002BC, 0xFFFFFFFF);
    CHECK(d.read9<uint32_t>(0x040002B4) == 0xFFFFFFFF);
    CHECK(d.debug_report().find("ARM9: PC=") != std::string::npos);

    // Registers keep what's written; 32-bit writes split into bytes.
    d.write9<uint32_t>(0x04000000, 0x00020000);
    CHECK(d.read9<uint32_t>(0x04000000) == 0x00020000);
    d.write9<uint16_t>(0x04000304, 0xFFFF);
    CHECK(d.read9<uint16_t>(0x04000304) == 0x820F);     // only the real bits stick
}

void test_hello_rom() {
    std::printf("[booting hello.nds]\n");
    std::vector<uint8_t> rom = read_file(DS_SOURCE_DIR "/tools/homebrew/hello.nds");
    CHECK(!rom.empty());
    if (rom.empty()) return;

    auto nds = std::make_unique<Nds>();
    Nds& d = *nds;
    CHECK(d.load_rom({1, 2, 3}) != "");                  // junk is rejected with a message
    CHECK(d.load_rom(rom) == "");
    CHECK(d.header.title == "HELLO DS");
    CHECK(d.arm9.r[15] == 0x02000000); CHECK(d.arm7.r[15] == 0x03800000);
    CHECK(d.arm9.mode() == Mode::System); CHECK(d.arm9.r[13] == 0x03002F7C);
    CHECK(d.read9<uint8_t>(0x027FFE00) == 'H');          // header copy left by the "BIOS"

    for (int i = 0; i < 4; i++) d.run_frame();
    CHECK(d.stop_reason.empty());
    const Framebuffer& top = d.top_screen();
    auto px = [&](int x, int y) { return top[y * SCREEN_W + x]; };
    CHECK(px(200, 150) == rgb(200 >> 3, (150 * 21) >> 7, 12));  // background gradient
    CHECK(px(128, 96) == rgb(31, 31, 31));               // white square in the middle
    CHECK(d.bottom_screen()[0] == 0xFF000000u);          // engine B: black
    uint32_t counter = d.read9<uint32_t>(0x02300000);
    CHECK(counter >= 2);                                 // the ARM7 is running
    CHECK(px(0, 5) == rgb(31, 31, 31));                  // ...and the ARM9 drew its bar

    d.set_keys(KeyRight | KeyA);                         // hold Right + A for 10 frames
    for (int i = 0; i < 10; i++) d.run_frame();
    CHECK(px(128, 96) != rgb(31, 0, 0));                 // the square moved away...
    CHECK(px(128 + 18, 96) == rgb(31, 0, 0));            // ...to the right, and turned red
    CHECK(d.read9<uint32_t>(0x02300000) > counter);
    CHECK(d.stop_reason.empty());
}

// systest.nds (tools/homebrew/systest) checks the Step 3b hardware from the
// inside: interrupts, timers, DMA, IPC, cartridge, BIOS calls. It records a
// result per test in main RAM; we read them out here.
void test_systest_rom() {
    std::printf("[systest.nds: interrupts, timers, DMA, IPC, cartridge, BIOS]\n");
    std::vector<uint8_t> rom = read_file(DS_SOURCE_DIR "/tools/homebrew/systest.nds");
    CHECK(!rom.empty());
    if (rom.empty()) return;
    auto nds = std::make_unique<Nds>();
    Nds& d = *nds;
    CHECK(d.load_rom(rom) == "");
    for (int frame = 0; frame < 600 && d.read9<uint32_t>(0x02300100 + 31 * 4) != 0xD0D0D0D0u; frame++)
        d.run_frame();
    CHECK(d.stop_reason.empty());
    CHECK(d.read9<uint32_t>(0x02300100 + 31 * 4) == 0xD0D0D0D0u);  // reached the end
    static const char* NAMES[] = { "VBlank IRQ + VBlankIntrWait", "Halt", "BIOS Div", "BIOS Sqrt",
        "BIOS CpuSet / CpuFastSet", "BIOS GetCRC16", "BIOS LZ77 unpack", "BIOS run-length unpack",
        "BIOS Huffman unpack", "timers (overflow IRQ + count-up)", "DMA (copy + fill)", "IPCSYNC",
        "IPC FIFO (with IRQs)", "cartridge read (polling)", "cartridge read (DMA)", "cartridge chip ID",
        "ARM7 VBlank IRQ + FIFO replies" };
    for (uint32_t i = 0; i < sizeof NAMES / sizeof *NAMES; i++) {
        uint32_t result = d.read9<uint32_t>(0x02300100 + i * 4);
        std::printf("  %-36s %s\n", NAMES[i], result == 1 ? "ok" : result == 0 ? "NOT RUN" : "FAILED");
        CHECK(result == 1);
    }
}

// gfxtest.nds draws a fixed scene with both 2D engines (see the comments in
// tools/homebrew/gfxtest/arm9.c). Each check below says why the pixel must be
// that colour.
void test_gfxtest_rom() {
    std::printf("[gfxtest.nds: 2D engines]\n");
    std::vector<uint8_t> rom = read_file(DS_SOURCE_DIR "/tools/homebrew/gfxtest.nds");
    CHECK(!rom.empty());
    if (rom.empty()) return;
    auto nds = std::make_unique<Nds>();
    Nds& d = *nds;
    CHECK(d.load_rom(rom) == "");
    for (int i = 0; i < 3; i++) d.run_frame();
    CHECK(d.read9<uint32_t>(0x02300000) == 0x600DF00Du);
    d.run_frame();
    auto top = [&](int x, int y) { return d.top_screen()[size_t(y * SCREEN_W + x)]; };
    auto bot = [&](int x, int y) { return d.bottom_screen()[size_t(y * SCREEN_W + x)]; };
    const uint32_t backdrop = rgb(2, 2, 2), red = rgb(31, 0, 0), green = rgb(0, 31, 0);
    const uint32_t blue = rgb(0, 0, 31), yellow = rgb(31, 31, 0), white = rgb(31, 31, 31);

    CHECK(top(0, 0) == red);        // BG0 tile 1 (priority 1) beats sprite 2 (priority 2)
    CHECK(top(7, 7) == red);
    CHECK(top(8, 0) == backdrop);   // nothing there: backdrop colour
    CHECK(top(21, 9) == green);     // tile 2 flipped left-right: its left half lands on the right
    CHECK(top(17, 9) == backdrop);  // ...and colour 0 is see-through
    CHECK(top(7, 23) == blue);      // tile 3 (row 2, col 0) flipped both ways: pixel (0,0) moves to (7,7)
    CHECK(top(0, 16) == backdrop);
    CHECK(top(9, 25) == yellow);    // same tile, palette 1
    CHECK(top(36, 40) == blue);     // BG1 (priority 0), scrolled 4 left: covers x 36-43...
    CHECK(top(43, 47) == blue);     // ...in front of BG0's red tile at x 40-47
    CHECK(top(44, 40) == red);      // BG0 shows where BG1 ends
    CHECK(top(35, 40) == backdrop);
    CHECK(top(100, 50) == white);   // 16x16 sprite at (100, 50)
    CHECK(top(115, 65) == white);
    CHECK(top(116, 50) == backdrop);
    CHECK(top(207, 100) == rgb(31, 0, 31));  // flipped sprite: its pixel (0,0) is drawn at the right
    CHECK(top(200, 100) == backdrop);
    CHECK(top(0, 150) == white);    // sprite at x = -4: only its right half shows
    CHECK(top(3, 150) == white);
    CHECK(top(4, 150) == backdrop);
    CHECK(top(44, 124) == white);   // affine, double size: 8x8 centred in a 16x16 box at (40, 120)
    CHECK(top(51, 131) == white);
    CHECK(top(43, 124) == backdrop);
    CHECK(top(52, 124) == backdrop);

    // Bottom: bitmap zoomed 2x (screen x,y shows bitmap x/2,y/2), then
    // master brightness halfway to black (each channel v -> v - v*8/16).
    auto dim = [](uint32_t v) { return v - v * 8 / 16; };
    CHECK(bot(40, 20) == rgb(dim(20 >> 3), dim(10 >> 3), dim(16)));
    CHECK(bot(255, 191) == rgb(dim(127 >> 3), dim(95 >> 3), dim(16)));
    CHECK(bot(20, 20) == rgb(0, 0, dim(10)));   // see-through pixel: backdrop shows
    CHECK(bot(21, 21) == rgb(0, 0, dim(10)));   // (zoomed: 2x2 screen pixels)
    CHECK(bot(22, 20) == rgb(dim(11 >> 3), dim(10 >> 3), dim(16)));
}


// fxtest.nds (Step 4b): windows, colour effects, mosaic, semi-transparent /
// window / bitmap sprites, the save chip from the ARM9, and the ARM7's SPI
// chips (touchscreen, firmware, power). See tools/homebrew/fxtest/*.c.
void test_fxtest_rom() {
    std::printf("[fxtest.nds: windows, blending, mosaic, sprites, touch, save chip]\n");
    std::vector<uint8_t> rom = read_file(DS_SOURCE_DIR "/tools/homebrew/fxtest.nds");
    CHECK(!rom.empty());
    if (rom.empty()) return;
    auto nds = std::make_unique<Nds>();
    Nds& d = *nds;
    CHECK(d.load_rom(rom) == "");
    CHECK(d.save_type() == Nds::SaveType::Flash512K);   // unknown game: the flash guess
    CHECK(d.save_type_guessed());
    for (int i = 0; i < 3; i++) d.run_frame();
    CHECK(d.read9<uint32_t>(0x02300000) == 0x600DF00Du);
    d.run_frame();
    CHECK(d.stop_reason.empty());
    auto top = [&](int x, int y) { return d.top_screen()[size_t(y * SCREEN_W + x)]; };
    auto bot = [&](int x, int y) { return d.bottom_screen()[size_t(y * SCREEN_W + x)]; };
    const uint32_t red = rgb(31, 0, 0), green = rgb(0, 31, 0), white = rgb(31, 31, 31), blue = rgb(0, 0, 31);

    // Top: outside the windows, green BG1 is blended half-and-half with red BG0.
    const uint32_t mix = rgb(15, 15, 0);   // (31*8 + 0*8) / 16 = 15 per channel
    CHECK(top(100, 100) == mix);
    CHECK(top(8, 8) == mix);
    CHECK(top(20, 20) == red);      // window 0: BG0 only
    CHECK(top(47, 47) == red);
    CHECK(top(40, 40) == red);      // windows 0 and 1 overlap: window 0 wins
    CHECK(top(48, 48) == green);    // window 1: BG0 + BG1, but no effects
    CHECK(top(79, 79) == green);
    CHECK(top(80, 80) == mix);      // window edges are "up to, not including" X2/Y2
    CHECK(top(120, 16) == green);   // sprite window (the 16x16 sprite's shape): BG1, no effects
    CHECK(top(135, 31) == green);
    CHECK(top(119, 20) == mix);
    CHECK(top(136, 20) == mix);
    CHECK(top(125, 32) == mix);
    CHECK(top(160, 16) == rgb(15, 31, 15));  // semi-transparent white over green: 8/16 each
    CHECK(top(167, 23) == rgb(15, 31, 15));
    CHECK(top(168, 16) == mix);
    CHECK(top(192, 16) == rgb(0, 15, 15));   // bitmap sprite: blue, its own alpha 8/16, over green
    CHECK(top(199, 23) == rgb(0, 15, 15));
    CHECK(top(195, 19) == mix);              // its see-through pixel

    // Bottom: 4x4 mosaic - each 4x4 block copies its top-left pixel.
    CHECK(bot(0, 0) == white);      // tile pixel (0,0)...
    CHECK(bot(3, 3) == white);      // ...fills the whole block
    CHECK(bot(1, 0) == white);
    CHECK(bot(4, 0) == blue);
    CHECK(bot(0, 4) == blue);
    CHECK(bot(5, 5) == blue);
    CHECK(bot(8, 8) == white);      // the next tile's pixel (0,0)
    CHECK(bot(11, 11) == white);
    CHECK(bot(12, 8) == blue);
    const uint32_t bright = rgb(15, 15, 23);  // (0,0,16) brightened 8/16: v + (31-v)*8/16
    CHECK(bot(32, 0) == bright);    // past BG0: brightened BG1
    CHECK(bot(200, 150) == bright);
    CHECK(bot(100, 100) == white);  // mosaic sprite: its pixel (0,0) fills a 4x4 block
    CHECK(bot(103, 103) == white);
    CHECK(bot(104, 100) == red);
    CHECK(bot(100, 104) == red);
    CHECK(bot(107, 107) == red);
    CHECK(bot(108, 100) == bright);

    // Save chip, as the ARM9 saw it (see test_save_chip in arm9.c)...
    const uint32_t save = 0x02300300;
    CHECK(d.read9<uint32_t>(save + 0) == 1);          // wrote "HI4B" and read it back
    CHECK(d.read9<uint32_t>(save + 4) == 0);          // write enable off after the write
    CHECK(d.read9<uint32_t>(save + 8) == 0x204013);   // flash ID: 512 KB
    CHECK(d.read9<uint32_t>(save + 12) == 0xFF);      // write without write-enable: ignored
    CHECK(d.read9<uint32_t>(save + 16) == 2);         // status after write enable
    // ...and as the front end will save it.
    const std::vector<uint8_t>& sav = d.save_data();
    CHECK(sav.size() == 512 * 1024);
    CHECK(sav[0x100] == 'H' && sav[0x101] == 'I' && sav[0x102] == '4' && sav[0x103] == 'B');
    CHECK(sav[0x0FF] == 0xFF && sav[0x200] == 0xFF);
    CHECK(d.take_save_changed());
    CHECK(!d.take_save_changed());                    // reported once

    // ARM7 SPI: firmware and power chip...
    const uint32_t touch = 0x02300200;
    CHECK(d.read9<uint32_t>(touch + 12) == 0x0200);   // calibration point 1, read from the firmware
    CHECK(d.read9<uint32_t>(touch + 16) == 0x0D);     // power register 0: backlights + sound on
    // ...and the touchscreen: nobody touching...
    CHECK(d.read9<uint32_t>(touch + 0) == 0);
    CHECK(d.read9<uint32_t>(touch + 4) == 0xFFF);
    CHECK((d.read9<uint32_t>(touch + 8) & 0x40) != 0);
    // ...then the pen at the two calibration points (raw = the firmware's values).
    d.set_touch(true, 32, 32);
    d.run_frame();
    CHECK(d.read9<uint32_t>(touch + 0) == 0x200);
    CHECK(d.read9<uint32_t>(touch + 4) == 0x200);
    CHECK((d.read9<uint32_t>(touch + 8) & 0x40) == 0);  // pen down
    d.set_touch(true, 224, 160);
    d.run_frame();
    CHECK(d.read9<uint32_t>(touch + 0) == 0xE00);
    CHECK(d.read9<uint32_t>(touch + 4) == 0x800);
    d.set_touch(false);
    d.run_frame();
    CHECK(d.read9<uint32_t>(touch + 4) == 0xFFF);
    CHECK((d.read9<uint32_t>(touch + 8) & 0x40) != 0);
    CHECK(d.stop_reason.empty());

    // Mode 6 "large bitmap" (engine A only): reuse this machine - the ARM9 is
    // just looping now. All four big VRAM banks become one 512 KB bitmap,
    // 512 wide x 1024 tall, one byte (palette index) per pixel.
    for (uint32_t bank = 0; bank < 4; bank++) d.write9<uint8_t>(0x04000240 + bank, uint8_t(0x81 | (bank << 3)));
    auto set_px = [&](uint32_t x, uint32_t y, uint8_t index) {
        uint32_t a = 0x06000000 + y * 512 + x;
        uint16_t v = d.read9<uint16_t>(a & ~1u);
        v = (a & 1) ? uint16_t((v & 0x00FF) | (index << 8)) : uint16_t((v & 0xFF00) | index);
        d.write9<uint16_t>(a & ~1u, v);
    };
    set_px(150, 620, 7);    // 620 lines down: past 256 KB, in bank C
    set_px(355, 10, 5);     // past x = 256
    d.write9<uint16_t>(0x0500000E, 0x7C1F);   // colour 7: magenta
    d.write9<uint16_t>(0x0500000A, 0x03E0);   // colour 5: green
    d.write9<uint16_t>(0x04000050, 0);        // no colour effects
    d.write9<uint16_t>(0x0400000C, 0);        // BG2CNT: 512x1024
    d.write9<uint16_t>(0x04000020, 0x100);    // BG2PA = 1 (no scaling)
    d.write9<uint16_t>(0x04000022, 0);
    d.write9<uint16_t>(0x04000024, 0);
    d.write9<uint16_t>(0x04000026, 0x100);    // BG2PD = 1
    d.write9<uint32_t>(0x04000028, 100 << 8); // BG2X: start 100 pixels in
    d.write9<uint32_t>(0x0400002C, 600 << 8); // BG2Y: start 600 lines down
    d.write9<uint32_t>(0x04000000, 0x00010406);  // mode 6, BG2 only
    d.run_frame();
    CHECK(top(50, 20) == rgb(31, 0, 31));     // bitmap (150, 620)
    CHECK(top(51, 20) == rgb(0, 0, 8));       // colour 0: backdrop
    d.write9<uint32_t>(0x0400002C, 0);        // BG2Y: back to the top
    d.run_frame();
    CHECK(top(255, 10) == rgb(0, 31, 0));     // bitmap (355, 10)
    CHECK(d.stop_reason.empty());
}

// The save chip without a game: commands sent straight to AUXSPICNT/DATA.
void test_save_chip() {
    std::printf("[save chip: EEPROM, flash, .sav files, infrared carts]\n");
    auto nds = std::make_unique<Nds>();
    Nds& d = *nds;
    // One SPI byte; last = let go of the chip afterwards (ends the command).
    auto aux = [&](uint8_t v, bool last = false) {
        d.write9<uint16_t>(0x040001A0, last ? 0xA000 : 0xA040);
        d.write9<uint8_t>(0x040001A2, v);
        return d.read9<uint8_t>(0x040001A2);
    };

    // 512-byte EEPROM: one address byte; address bit 8 rides in the command.
    d.set_save_type(Nds::SaveType::Eeprom512);
    aux(0x06, true);                                      // write enable
    aux(0x0A); aux(0x10); aux(0x42, true);                // write, high half: 0x110 = 0x42
    CHECK(d.save_data()[0x110] == 0x42);
    aux(0x0B); aux(0x10); CHECK(aux(0, true) == 0x42);    // read, high half
    aux(0x03); aux(0x10); CHECK(aux(0, true) == 0xFF);    // read, low half: still blank
    aux(0x06, true);
    aux(0x02); aux(0x0E); aux(1); aux(2); aux(3, true);   // writes wrap within a 16-byte page
    CHECK(d.save_data()[0x0E] == 1 && d.save_data()[0x0F] == 2 && d.save_data()[0x00] == 3);
    aux(0x02); aux(0x20); aux(9, true);                   // write enable was used up
    CHECK(d.save_data()[0x20] == 0xFF);

    // 64 KB EEPROM: two address bytes.
    d.set_save_type(Nds::SaveType::Eeprom64K);
    aux(0x06, true);
    aux(0x02); aux(0x12); aux(0x34); aux(0xAB); aux(0xCD, true);
    CHECK(d.save_data()[0x1234] == 0xAB && d.save_data()[0x1235] == 0xCD);
    aux(0x03); aux(0x12); aux(0x34); CHECK(aux(0) == 0xAB); CHECK(aux(0, true) == 0xCD);
    aux(0x9F); CHECK(aux(0, true) == 0xFF);               // EEPROMs have no ID command

    // Flash: page program can only clear bits; erase sets them back to 0xFF.
    d.set_save_type(Nds::SaveType::Flash256K);
    aux(0x9F); CHECK(aux(0) == 0x20); CHECK(aux(0) == 0x40); CHECK(aux(0, true) == 0x12);
    aux(0x06, true);
    aux(0x02); aux(0); aux(0x03); aux(0); aux(0xF0, true);   // program 0x300 = 0xF0
    aux(0x06, true);
    aux(0x02); aux(0); aux(0x03); aux(0); aux(0x3C, true);   // 0xF0 & 0x3C = 0x30
    CHECK(d.save_data()[0x300] == 0x30);
    aux(0x0B); aux(0); aux(0x03); aux(0); aux(0); CHECK(aux(0, true) == 0x30);  // fast read: dummy byte
    aux(0x06, true);
    aux(0xDB); aux(0); aux(0x03); aux(0x80, true);           // erase the page
    CHECK(d.save_data()[0x300] == 0xFF);

    // .sav files: the size decides the chip; DeSmuME's footer is skipped.
    CHECK(d.load_save(std::vector<uint8_t>(8 * 1024, 0x11)));
    CHECK(d.save_type() == Nds::SaveType::Eeprom8K && d.save_data()[5] == 0x11);
    CHECK(!d.load_save(std::vector<uint8_t>(1000, 0)));
    std::vector<uint8_t> dsv(64 * 1024, 0x22);
    const char tag[] = "|-DESMUME SAVE-|";
    std::vector<uint8_t> footer(122, 0);
    std::copy(tag, tag + 16, footer.end() - 16);
    dsv.insert(dsv.end(), footer.begin(), footer.end());
    CHECK(d.load_save(dsv));
    CHECK(d.save_type() == Nds::SaveType::Eeprom64K && d.save_data().size() == 64 * 1024);

    // Pokemon carts: known save type, and the infrared chip in front of the
    // flash (each command starts with an IR byte: 00 = pass through).
    std::vector<uint8_t> rom = read_file(DS_SOURCE_DIR "/tools/homebrew/fxtest.nds");
    CHECK(!rom.empty());
    if (rom.empty()) return;
    rom[0x0C] = 'I'; rom[0x0D] = 'P'; rom[0x0E] = 'K'; rom[0x0F] = 'E';  // pretend: HeartGold
    CHECK(d.load_rom(rom) == "");
    CHECK(d.save_type() == Nds::SaveType::Flash512K && !d.save_type_guessed());
    aux(0x08); CHECK(aux(0, true) == 0xAA);               // IR chip ID
    aux(0x00); aux(0x9F); aux(0); CHECK(aux(0) == 0x40); CHECK(aux(0, true) == 0x13);
}

// synctest.nds: the IPCSYNC handshake every NitroSDK game does at start-up
// (Pokemon Platinum hung here). The ARM7 counts 8 -> 0, pausing with the
// BIOS's WaitByLoop after each number; the ARM9 has to echo each one
// during that pause. If WaitByLoop takes no time, it never can.
void test_synctest_rom() {
    std::printf("[synctest.nds: start-up handshake]\n");
    std::vector<uint8_t> rom = read_file(DS_SOURCE_DIR "/tools/homebrew/synctest.nds");
    CHECK(!rom.empty());
    if (rom.empty()) return;
    auto nds = std::make_unique<Nds>();
    Nds& d = *nds;
    CHECK(d.load_rom(rom) == "");
    for (int i = 0; i < 30 && d.read9<uint32_t>(0x02300400) != 0x5EC0D0E7u; i++) d.run_frame();
    CHECK(d.read9<uint32_t>(0x02300400) == 0x5EC0D0E7u);   // got to 0
    CHECK(d.read9<uint32_t>(0x02300404) < 3);              // without restarting over and over
    CHECK(d.stop_reason.empty());
}

// The firmware chip on the ARM7's SPI bus, driven directly: games write to
// it (Pokemon Platinum waits at boot for the "write enabled" status bit).
void test_firmware_writes() {
    std::printf("[firmware flash: writes]\n");
    std::vector<uint8_t> rom = read_file(DS_SOURCE_DIR "/tools/homebrew/fxtest.nds");
    CHECK(!rom.empty());
    if (rom.empty()) return;
    auto nds = std::make_unique<Nds>();
    Nds& d = *nds;
    CHECK(d.load_rom(rom) == "");   // (builds the firmware image)
    auto spi = [&](uint8_t v, bool last = false) {   // device 1 = firmware
        d.write7<uint16_t>(0x040001C0, uint16_t(0x8100 | (last ? 0 : 0x0800)));
        d.write7<uint8_t>(0x040001C2, v);
        return d.read7<uint8_t>(0x040001C2);
    };
    spi(0x05); CHECK(spi(0, true) == 0x00);          // status: not write-enabled
    spi(0x06, true);                                 // write enable
    spi(0x05); CHECK(spi(0, true) == 0x02);          // now it is
    spi(0x0A); spi(0x03); spi(0xFF); spi(0x00); spi(0x12); spi(0x34, true);  // page write at 0x3FF00
    spi(0x05); CHECK(spi(0, true) == 0x00);          // used up
    spi(0x03); spi(0x03); spi(0xFF); spi(0x00); CHECK(spi(0) == 0x12); CHECK(spi(0, true) == 0x34);
    spi(0x0B); spi(0x03); spi(0xFF); spi(0x00); spi(0); CHECK(spi(0, true) == 0x12);   // fast read
    spi(0x0A); spi(0x03); spi(0xFF); spi(0x00); spi(0x99, true);   // no write enable: ignored
    spi(0x03); spi(0x03); spi(0xFF); spi(0x00); CHECK(spi(0, true) == 0x12);
    CHECK(d.read9<uint16_t>(0x04000300) == 1);       // POSTFLG (and its neighbour byte reads 0)
}
}  // namespace

void run_nds_tests() {
    test_memory_map();
    test_hello_rom();
    test_systest_rom();
    test_gfxtest_rom();
    test_fxtest_rom();
    test_save_chip();
    test_synctest_rom();
    test_firmware_writes();
}
