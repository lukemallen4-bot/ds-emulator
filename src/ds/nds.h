// The whole DS: both CPUs, all memory, and the I/O registers that connect
// them to the hardware. Step 3a: memory map, ROM loading ("direct boot"),
// a per-scanline frame loop, buttons, and the simplest display mode.
#pragma once

#include "cpu/arm_cpu.h"
#include "ds/rom.h"
#include <array>
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace ds {

constexpr int SCREEN_W = 256;
constexpr int SCREEN_H = 192;
using Framebuffer = std::array<uint32_t, SCREEN_W * SCREEN_H>;  // 0xAARRGGBB

// DS buttons. (On the real hardware a pressed button reads as 0; the
// front end passes "1 = pressed" and the I/O code flips it.)
enum Key : uint32_t {
    KeyA = 1u << 0, KeyB = 1u << 1, KeySelect = 1u << 2, KeyStart = 1u << 3,
    KeyRight = 1u << 4, KeyLeft = 1u << 5, KeyUp = 1u << 6, KeyDown = 1u << 7,
    KeyR = 1u << 8, KeyL = 1u << 9, KeyX = 1u << 10, KeyY = 1u << 11,
};

class Nds;

// Each CPU sees memory differently, so each gets its own bus.
class Arm9Bus : public Bus {
public:
    explicit Arm9Bus(Nds& nds) : nds_(nds) {}
    uint8_t read8(uint32_t a) override;
    uint16_t read16(uint32_t a) override;
    uint32_t read32(uint32_t a) override;
    void write8(uint32_t a, uint8_t v) override;
    void write16(uint32_t a, uint16_t v) override;
    void write32(uint32_t a, uint32_t v) override;
private:
    Nds& nds_;
};

class Arm7Bus : public Bus {
public:
    explicit Arm7Bus(Nds& nds) : nds_(nds) {}
    uint8_t read8(uint32_t a) override;
    uint16_t read16(uint32_t a) override;
    uint32_t read32(uint32_t a) override;
    void write8(uint32_t a, uint8_t v) override;
    void write16(uint32_t a, uint16_t v) override;
    void write32(uint32_t a, uint32_t v) override;
private:
    Nds& nds_;
};

class Nds {
public:
    Nds();

    // Load a .nds file and set everything up the way the BIOS + firmware
    // would leave it ("direct boot"). Returns "" or an error message.
    std::string load_rom(const std::vector<uint8_t>& rom);

    // Run one 60 Hz frame (263 scanlines) on both CPUs.
    void run_frame();

    void set_keys(uint32_t pressed) { keys_ = pressed; }  // Key bits, 1 = pressed
    const Framebuffer& top_screen() const { return top_; }
    const Framebuffer& bottom_screen() const { return bottom_; }

    ArmCpu arm9{ArmArch::ARMv5TE};
    ArmCpu arm7{ArmArch::ARMv4T};
    RomHeader header;
    std::string stop_reason;  // set if a CPU hit something not emulated yet
    uint64_t frame_count = 0;

    // Memory as each CPU sees it (T = uint8_t / uint16_t / uint32_t).
    template <typename T> T read9(uint32_t addr);
    template <typename T> void write9(uint32_t addr, T value);
    template <typename T> T read7(uint32_t addr);
    template <typename T> void write7(uint32_t addr, T value);

    // Rough speed until real cycle counting: instructions per scanline.
    // (A line is 2130 ARM7 cycles; the ARM9 runs at twice the clock.
    // Assumes ~2 cycles per instruction on average.)
    static constexpr int ARM9_STEPS_PER_LINE = 2130;
    static constexpr int ARM7_STEPS_PER_LINE = 1065;
    static constexpr int LINES_PER_FRAME = 263;  // 192 visible + 71 VBlank

private:
    // --- memory ---
    std::vector<uint8_t> main_ram_;      // 4 MB    0x02000000  shared by both CPUs
    std::vector<uint8_t> shared_wram_;   // 32 KB   0x03000000  split by WRAMCNT
    std::vector<uint8_t> arm7_wram_;     // 64 KB   0x03800000  ARM7 only
    std::vector<uint8_t> itcm_, dtcm_;   // 32 + 16 KB inside the ARM9
    std::vector<uint8_t> palette_, oam_; // 2 KB each (both graphics engines)
    std::vector<uint8_t> bios9_, bios7_; // 4 KB / 16 KB (Step 3b: load dumps)
    std::array<std::vector<uint8_t>, 9> vram_;  // banks A-I, 656 KB total

    uint8_t* shared_wram9(uint32_t addr);  // nullptr = not mapped to that CPU
    uint8_t* shared_wram7(uint32_t addr);
    uint8_t* vram9(uint32_t addr);

    // --- I/O registers (0x04000000) ---
    uint8_t io_read9(uint32_t addr);
    void io_write9(uint32_t addr, uint8_t value);
    uint8_t io_read7(uint32_t addr);
    void io_write7(uint32_t addr, uint8_t value);
    uint8_t io_common_read(uint32_t addr, uint16_t dispstat, bool& handled);
    void unhandled(const char* cpu, const char* what, uint32_t addr);

    uint32_t dispcnt_a_ = 0, dispcnt_b_ = 0;  // display control, engine A / B
    uint16_t dispstat9_ = 0, dispstat7_ = 0;  // writable bits only
    uint16_t vcount_ = 0;                     // current scanline
    uint16_t powcnt1_ = 0, powcnt2_ = 0;
    std::array<uint8_t, 9> vramcnt_{};        // VRAM bank control A-I
    uint8_t wramcnt_ = 0;                     // shared WRAM split
    uint32_t keys_ = 0;
    // Interrupt registers: stored now, used in Step 5.
    uint32_t ime9_ = 0, ie9_ = 0, if9_ = 0, ime7_ = 0, ie7_ = 0, if7_ = 0;

    std::set<uint64_t> logged_;  // each unhandled address is reported once
    int log_budget_ = 60;

    // --- running ---
    Arm9Bus bus9_{*this};
    Arm7Bus bus7_{*this};
    bool rom_loaded_ = false;
    bool stopped9_ = false, stopped7_ = false;
    void run_cpu(ArmCpu& cpu, bool& stopped, const char* name, int steps);
    void render_screens();
    void render_engine_a(Framebuffer& out);

    Framebuffer top_{}, bottom_{};
};

}  // namespace ds
