// The whole DS: both CPUs, all memory, and the hardware around them.
//   nds.cpp       memory maps, ROM loading, the frame loop, display
//   nds_io.cpp    I/O registers: interrupts, timers, DMA, IPC, cartridge
//   nds_gfx.cpp   the 2D graphics engines
//   nds_spi.cpp   touchscreen, firmware, power chip, cartridge save chip
//   hle_bios.cpp  BIOS calls (SWIs) done in C++
#pragma once

#include "cpu/arm_cpu.h"
#include "ds/rom.h"
#include <array>
#include <cstdint>
#include <deque>
#include <set>
#include <string>
#include <unordered_map>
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

// Interrupt sources: bit numbers in IE / IF.
enum Irq : int {
    IrqVBlank = 0, IrqHBlank = 1, IrqVCount = 2, IrqTimer0 = 3,  // timers: 3-6
    IrqDma0 = 8,                                                   // DMA: 8-11
    IrqKeypad = 12, IrqIpcSync = 16, IrqIpcSendEmpty = 17, IrqIpcRecvNotEmpty = 18,
    IrqCartDone = 19, IrqSpi = 23,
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
    // A snapshot of where both CPUs are and what they've been reading -
    // for working out why a game is stuck (the front end prints it on F12).
    std::string debug_report();
    const std::string& secure_area_note() const { return secure_area_note_; }
    // Touchscreen: pen down at (x, y) in bottom-screen pixels, or lifted.
    void set_touch(bool down, int x = 0, int y = 0);

    // Game saves: the cartridge's save chip. The front end loads the .sav
    // file after load_rom and writes it back when take_save_changed() says so.
    enum class SaveType { None, Eeprom512, Eeprom8K, Eeprom64K, Eeprom128K, Flash256K, Flash512K, Flash1M };
    SaveType save_type() const { return save_.type; }
    bool save_type_guessed() const { return save_guessed_; }  // unknown game: we guessed
    static const char* save_type_name(SaveType t);
    void set_save_type(SaveType t);                            // a fresh, blank chip
    bool load_save(const std::vector<uint8_t>& file);          // false = unrecognised size
    const std::vector<uint8_t>& save_data() const { return save_.data; }
    bool take_save_changed() { bool c = save_.changed; save_.changed = false; return c; }
    const Framebuffer& top_screen() const { return top_; }
    const Framebuffer& bottom_screen() const { return bottom_; }

    ArmCpu arm9{ArmArch::ARMv5TE};
    ArmCpu arm7{ArmArch::ARMv4T};
    RomHeader header;
    std::string stop_reason;  // set if a CPU crashed or hit something not emulated
    uint64_t frame_count = 0;

    // Memory as each CPU sees it (T = uint8_t / uint16_t / uint32_t).
    template <typename T> T read9(uint32_t addr);
    template <typename T> void write9(uint32_t addr, T value);
    template <typename T> T read7(uint32_t addr);
    template <typename T> void write7(uint32_t addr, T value);

    // Rough timing until real cycle counting. A scanline is 2130 cycles of
    // the 33 MHz bus clock; the ARM9 runs at twice that, and we assume about
    // 2 cycles per instruction. Each line is run in SLICES small pieces so
    // the CPUs, timers and the cartridge stay roughly in step.
    static constexpr int CYCLES_PER_LINE = 2130;  // 33 MHz cycles
    static constexpr int LINES_PER_FRAME = 263;   // 192 visible + 71 VBlank
    static constexpr int SLICES_PER_LINE = 34;
    static constexpr int ARM9_STEPS_PER_SLICE = 64;
    static constexpr int ARM7_STEPS_PER_SLICE = 32;
    static constexpr int HBLANK_SLICE = 25;       // HBlank: roughly the last 27% of a line

private:
    friend class Arm9Bus;
    friend class Arm7Bus;

    // --- memory ---
    std::vector<uint8_t> main_ram_;      // 4 MB    0x02000000  shared by both CPUs
    std::vector<uint8_t> shared_wram_;   // 32 KB   0x03000000  split by WRAMCNT
    std::vector<uint8_t> arm7_wram_;     // 64 KB   0x03800000  ARM7 only
    std::vector<uint8_t> itcm_, dtcm_;   // 32 + 16 KB inside the ARM9
    std::vector<uint8_t> palette_, oam_; // 2 KB each (both graphics engines)
    std::vector<uint8_t> bios9_, bios7_; // 4 KB / 16 KB: our stub (hle_bios_stub.h)
    std::array<std::vector<uint8_t>, 9> vram_;  // banks A-I, 656 KB total

    uint8_t* shared_wram9(uint32_t addr);  // nullptr = not mapped to that CPU
    uint8_t* shared_wram7(uint32_t addr);
    uint8_t* vram9(uint32_t addr);
    template <typename T> T read(int cpu, uint32_t addr) { return cpu == 0 ? read9<T>(addr) : read7<T>(addr); }
    template <typename T> void write(int cpu, uint32_t addr, T v) { if (cpu == 0) write9<T>(addr, v); else write7<T>(addr, v); }
    ArmCpu& cpu(int c) { return c == 0 ? arm9 : arm7; }

    // --- I/O registers (nds_io.cpp). c = 0 for the ARM9, 1 for the ARM7 ---
    uint8_t io_read(int c, uint32_t addr);
    void io_write(int c, uint32_t addr, uint8_t value);
    template <typename T> bool io_read_special(int c, uint32_t addr, T& out);
    template <typename T> bool io_write_special(int c, uint32_t addr, T value);
    void unhandled(int c, const char* what, uint32_t addr);

    // Display
    uint16_t vcount_ = 0;
    bool hblank_ = false;
    uint16_t powcnt1_ = 0, powcnt2_ = 0;
    std::array<uint8_t, 9> vramcnt_{};
    uint8_t wramcnt_ = 0;
    uint32_t keys_ = 0;
    uint16_t exmemcnt_ = 0;   // bit 11: which CPU owns the cartridge slot (0 = ARM9)
    uint8_t postflg_[2] = {};

    // Things each CPU has its own copy of.
    struct Timer {
        uint16_t reload = 0, counter = 0;
        uint8_t control = 0;   // prescaler, count-up, IRQ, start
        uint32_t sub = 0;      // bus cycles towards the next prescaled tick
    };
    struct Dma {
        uint32_t sad = 0, dad = 0, cnt = 0;      // the registers as written
        uint32_t src = 0, dst = 0, count = 0;    // internal copies, latched at start
    };
    struct CpuHw {
        uint32_t ime = 0, ie = 0, iflags = 0;    // interrupt master enable / enable / flags
        uint16_t dispstat = 0;                   // writable DISPSTAT bits
        std::array<Timer, 4> timers{};
        std::array<Dma, 4> dma{};
        uint16_t ipcsync = 0;                    // our output bits (8-11) + IRQ enable (14)
        uint16_t fifocnt = 0;                    // our IRQ enables (2, 10) + FIFO enable (15)
        bool fifo_error = false;
        uint32_t fifo_last = 0;                  // last word received (read again when empty)
        std::deque<uint32_t> fifo_in;            // words the OTHER CPU sent us (max 16)
        std::unordered_map<uint32_t, uint8_t> other_io;  // registers we just store for now
    };
    std::array<CpuHw, 2> hw_;

    // Maths unit (ARM9 only): 64-bit divider and square root. Answers are
    // ready instantly here (the real one takes a few dozen cycles).
    struct MathUnit {
        uint16_t divcnt = 0, sqrtcnt = 0;
        uint64_t numer = 0, denom = 0, quot = 0, rem = 0;
        uint64_t sqrt_param = 0;
        uint32_t sqrt_result = 0;
    };
    MathUnit math_;
    void run_divider();
    void run_sqrt();
    bool math_read(uint32_t addr, uint8_t& out) const;
    bool math_write(uint32_t addr, uint8_t value);

    // Debugging aid (nds_debug.cpp): what each CPU has been doing lately.
    struct IoRead { uint32_t addr, value; };
    std::array<std::array<IoRead, 32>, 2> io_trace_{};
    std::array<uint32_t, 2> io_trace_pos_{};
    std::array<std::array<uint32_t, 4096>, 2> pc_samples_{};
    uint32_t pc_sample_pos_ = 0;
    void note_io_read(int c, uint32_t addr, uint32_t value) {
        io_trace_[size_t(c)][io_trace_pos_[size_t(c)]++ & 31] = { addr, value };
    }
    std::string secure_area_note_;
    std::array<std::array<uint32_t, 16>, 2> fifo_trace_{};   // last words each CPU sent
    std::array<uint32_t, 2> fifo_trace_pos_{};

    // Interrupts
    void raise_irq(int c, int bit);
    void update_irq(int c);
    // Timers
    void run_timers(int c, uint32_t cycles);
    void timer_tick(int c, int t, uint32_t ticks);
    // DMA
    enum class DmaTiming { Immediate, VBlank, HBlank, DisplayStart, MainMemDisplay, Cart, GbaCart, GeometryFifo, Wifi };
    DmaTiming dma_timing(int c, int ch) const;
    void dma_control_written(int c, int ch, uint32_t old_cnt);
    void trigger_dma(int c, DmaTiming when);
    void run_dma(int c, int ch);
    // IPC: the two CPUs' mailbox
    void fifo_send(int c, uint32_t value);
    uint32_t fifo_receive(int c);
    // Cartridge
    std::vector<uint8_t> rom_;
    uint32_t romctrl_ = 0;
    uint16_t auxspicnt_ = 0;
    std::array<uint8_t, 8> cart_cmd_{};
    std::vector<uint8_t> cart_data_;
    size_t cart_pos_ = 0;
    void cart_start();
    uint32_t cart_read_word();
    int cart_owner() const { return (exmemcnt_ & 0x800) ? 1 : 0; }

    // --- 2D graphics (nds_gfx.cpp) ---
    // Two engines: A (index 0, the main one) and B (index 1). Their
    // registers are kept as raw bytes (0x04000000 / 0x04001000 + 0..0x6F)
    // and decoded while drawing each scanline.
    struct Engine {
        std::array<uint8_t, 0x70> regs{};
        std::array<int32_t, 2> ref_x{}, ref_y{};  // BG2/BG3 affine position, moves down the screen
        uint16_t r16(uint32_t off) const { return uint16_t(regs[off] | (regs[off + 1] << 8)); }
        uint32_t r32(uint32_t off) const { return r16(off) | (uint32_t(r16(off + 2)) << 16); }
        uint32_t dispcnt() const { return r32(0); }
    };
    std::array<Engine, 2> eng_;
    void engine_reg_written(int e, uint32_t off);
    void reload_affine_refs(int e, int which);

    // VRAM as the graphics engines see it: 16 KB pages, each pointing at the
    // bank(s) mapped there by VRAMCNT. (Banks can overlap; then they're OR'd.)
    enum VramRegion { VramBgA, VramBgB, VramObjA, VramObjB, VramArm7, VramRegionCount };
    struct VramPage { std::array<uint8_t*, 3> banks{}; uint8_t count = 0; };
    std::array<std::vector<VramPage>, VramRegionCount> vram_map_;
    std::array<std::array<uint8_t*, 4>, 2> bg_extpal_{};   // [engine][slot]: 8 KB each
    std::array<uint8_t*, 2> obj_extpal_{};                 // [engine]: 8 KB
    void rebuild_vram_map();
    uint8_t vram_byte(VramRegion r, uint32_t offset) const;
    uint16_t vram_half(VramRegion r, uint32_t offset) const { return uint16_t(vram_byte(r, offset) | (vram_byte(r, offset + 1) << 8)); }

    // One line of sprites: colour + priority of the front-most sprite pixel,
    // how it blends (0 = normal, 0xFF = semi-transparent, 1-16 = bitmap
    // sprite alpha), and the shape of the sprite window.
    struct ObjLine {
        uint16_t color[SCREEN_W];
        uint8_t prio[SCREEN_W];
        uint8_t blend[SCREEN_W];
        bool window[SCREEN_W];
    };
    enum AffineKind { AffinePlain, AffineExtended, AffineLarge };
    void render_line(int e, int line);
    void render_text_bg(int e, int bg, int line, uint16_t* out);
    void render_affine_bg(int e, int bg, int line, AffineKind kind, uint16_t* out);
    void render_sprites(int e, int line, ObjLine& obj);

    // --- SPI (nds_spi.cpp) ---
    uint16_t spicnt_ = 0;
    uint8_t spidata_ = 0;
    struct SpiChip { bool selected = false; uint8_t cmd = 0; uint32_t count = 0, addr = 0, page_pos = 0; };
    SpiChip pm_, fw_;                       // power management, firmware
    bool fw_write_enable_ = false;
    std::array<uint8_t, 8> pm_regs_{};
    std::vector<uint8_t> firmware_;
    int tsc_pos_ = 0;                       // touchscreen: which answer byte is next
    uint16_t tsc_result_ = 0;
    bool touch_down_ = false;
    uint16_t touch_x_ = 0, touch_y_ = 0;    // raw 12-bit readings
    void spi_control_written();
    void spi_data_written(uint8_t v);
    void spi_release();
    uint8_t power_transfer(uint8_t v);
    uint8_t firmware_transfer(uint8_t v);
    uint8_t touch_transfer(uint8_t v);
    void build_firmware(const uint8_t* user_settings);

    struct SaveChip {
        SaveType type = SaveType::None;
        std::vector<uint8_t> data;
        bool selected = false, write_enable = false, changed = false;
        uint8_t cmd = 0;
        uint32_t count = 0, addr = 0, page_pos = 0;
        bool infrared = false;              // Pokemon HG/SS, B/W: IR chip in front of the flash
        uint8_t ir_cmd = 0;
        uint32_t ir_pos = 0;
    };
    SaveChip save_;
    bool save_guessed_ = false;
    uint8_t auxspidata_ = 0;
    void choose_save_type();
    void aux_control_written();
    void aux_data_written(uint8_t v);
    void save_release();
    uint8_t save_transfer(uint8_t v);
    uint8_t save_chip_transfer(uint8_t v);

    // --- BIOS calls (hle_bios.cpp) ---
    bool hle_swi(int c, uint32_t number);
    void bios_intr_wait(int c, bool discard_old, uint32_t mask);
    bool intr_waiting_[2] = {};  // inside IntrWait, sleeping until the interrupt
    bool wait_loop_active_[2] = {};  // inside WaitByLoop...
    uint64_t wait_loop_left_[2] = {};  // ...with this many steps to go
    std::vector<uint8_t> bios_read_block(int c, uint32_t addr, uint32_t size);

    std::set<uint64_t> logged_;  // each unhandled address is reported once
    int log_budget_ = 60;

    // --- running ---
    Arm9Bus bus9_{*this};
    Arm7Bus bus7_{*this};
    bool rom_loaded_ = false;
    bool stopped9_ = false, stopped7_ = false;
    void run_cpu(ArmCpu& cpu, bool& stopped, const char* name, int steps);
    void start_line(int line);
    Framebuffer& screen_of(int e) { return ((powcnt1_ & 0x8000) != 0) == (e == 0) ? top_ : bottom_; }

    Framebuffer top_{}, bottom_{};
};

}  // namespace ds
