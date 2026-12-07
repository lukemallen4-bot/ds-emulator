// Step 3a tests: the DS memory map, and booting our own homebrew ROM
// (tools/homebrew/hello.nds) with no window - checking the pixels it draws.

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

}  // namespace

void run_nds_tests() {
    test_memory_map();
    test_hello_rom();
    test_systest_rom();
    test_gfxtest_rom();
}
