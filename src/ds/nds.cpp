#include "ds/nds.h"
#include <cstdio>
#include <cstring>

namespace ds {

namespace {

// Read/write a little-endian value at a byte pointer. (memcpy is the safe
// C++ way to do an unaligned load; the compiler turns it into one move.)
template <typename T> T load(const uint8_t* p) { T v; std::memcpy(&v, p, sizeof(T)); return v; }
template <typename T> void store(uint8_t* p, T v) { std::memcpy(p, &v, sizeof(T)); }

// Pick one byte out of a register, given the byte's I/O address.
uint8_t byte32(uint32_t reg, uint32_t addr) { return uint8_t(reg >> (8 * (addr & 3))); }
uint8_t byte16(uint32_t reg, uint32_t addr) { return uint8_t(reg >> (8 * (addr & 1))); }
template <typename R> void set_byte32(R& reg, uint32_t addr, uint8_t v) {
    uint32_t shift = 8 * (addr & 3);
    reg = R((reg & ~(R(0xFF) << shift)) | (R(v) << shift));
}
template <typename R> void set_byte16(R& reg, uint32_t addr, uint8_t v) {
    uint32_t shift = 8 * (addr & 1);
    reg = R((reg & ~(R(0xFF) << shift)) | (R(v) << shift));
}

// DS colours are 15-bit: 5 bits each of red, green, blue ("BGR555").
uint32_t bgr555_to_argb(uint16_t c) {
    uint32_t r = c & 0x1F, g = (c >> 5) & 0x1F, b = (c >> 10) & 0x1F;
    r = (r << 3) | (r >> 2); g = (g << 3) | (g >> 2); b = (b << 3) | (b >> 2);
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

// VRAM banks A-I: size, and where each appears in the ARM9's "LCDC" area
// (0x06800000), the plain mapping where the CPU can read/write every bank.
constexpr std::array<uint32_t, 9> VRAM_SIZE = {
    128 * 1024, 128 * 1024, 128 * 1024, 128 * 1024, 64 * 1024, 16 * 1024, 16 * 1024, 32 * 1024, 16 * 1024 };
constexpr std::array<uint32_t, 9> VRAM_LCDC_OFFSET = {
    0x00000, 0x20000, 0x40000, 0x60000, 0x80000, 0x90000, 0x94000, 0x98000, 0xA0000 };

}  // namespace

Nds::Nds()
    : main_ram_(4 * 1024 * 1024), shared_wram_(32 * 1024), arm7_wram_(64 * 1024),
      itcm_(32 * 1024), dtcm_(16 * 1024), palette_(2 * 1024), oam_(2 * 1024),
      bios9_(4 * 1024), bios7_(16 * 1024) {
    for (size_t i = 0; i < vram_.size(); i++) vram_[i].assign(VRAM_SIZE[i], 0);
    arm9.bus = &bus9_;
    arm7.bus = &bus7_;
}

// ===========================================================================
// ROM loading - "direct boot"
// ===========================================================================
// On a real DS the BIOS and firmware check the cartridge, copy the two
// programs into RAM, set up the CPUs and jump in. Direct boot does that
// copying and setup ourselves, so no BIOS dump is needed to get started.
std::string Nds::load_rom(const std::vector<uint8_t>& rom) {
    RomHeader h;
    std::string err = parse_rom_header(rom, h);
    if (!err.empty()) return err;

    auto in_main_ram = [](const CpuBinary& b) {
        return b.ram_address >= 0x02000000 && uint64_t(b.ram_address) + b.size <= 0x02400000;
    };
    auto in_arm7_wram = [](const CpuBinary& b) {
        return b.ram_address >= 0x037F8000 && uint64_t(b.ram_address) + b.size <= 0x03810000;
    };
    if (!in_main_ram(h.arm9)) return "ARM9 code doesn't load into main RAM";
    if (!in_main_ram(h.arm7) && !in_arm7_wram(h.arm7)) return "ARM7 code doesn't load into RAM";

    // Fresh hardware state.
    for (auto* mem : { &main_ram_, &shared_wram_, &arm7_wram_, &itcm_, &dtcm_, &palette_, &oam_ })
        std::fill(mem->begin(), mem->end(), 0);
    for (auto& bank : vram_) std::fill(bank.begin(), bank.end(), 0);
    dispcnt_a_ = dispcnt_b_ = 0; dispstat9_ = dispstat7_ = 0; vcount_ = 0;
    vramcnt_.fill(0); keys_ = 0;
    ime9_ = ie9_ = if9_ = ime7_ = ie7_ = if7_ = 0;
    logged_.clear(); log_budget_ = 60;
    arm9.reset(0xFFFF0000);  // ARM9 BIOS lives at the top of memory
    arm7.reset(0x00000000);

    // What the firmware leaves behind: shared WRAM given to the ARM7,
    // both screens powered with engine A on the top screen.
    wramcnt_ = 3;
    powcnt1_ = 0x820F;
    powcnt2_ = 0x0001;

    // Copy each CPU's program from the file into RAM.
    for (uint32_t i = 0; i < h.arm9.size; i++)
        write9<uint8_t>(h.arm9.ram_address + i, rom[h.arm9.rom_offset + i]);
    for (uint32_t i = 0; i < h.arm7.size; i++)
        write7<uint8_t>(h.arm7.ram_address + i, rom[h.arm7.rom_offset + i]);

    // The BIOS leaves a copy of the cartridge header near the top of main
    // RAM, plus the cartridge chip ID. Games read these.
    for (uint32_t i = 0; i < 0x170; i++) write9<uint8_t>(0x027FFE00 + i, rom[i]);
    for (uint32_t addr : { 0x027FF800u, 0x027FF804u, 0x027FFC00u, 0x027FFC04u })
        write9<uint32_t>(addr, 0x00001FC2);  // chip ID (a typical value)
    write9<uint16_t>(0x027FF808, h.header_crc);
    write9<uint16_t>(0x027FFC08, h.header_crc);
    write9<uint16_t>(0x027FFC10, 0x5835);
    write9<uint16_t>(0x027FFC40, 0x0001);    // "booted from cartridge"

    // ARM9 memory setup as the BIOS leaves it: DTCM (16 KB) at 0x03000000,
    // ITCM at 0, both switched on, exception vectors high (0xFFFF0000).
    arm9.cp15.write(9, 1, 0, 0x0300000A);                          // DTCM region
    arm9.cp15.write(9, 1, 1, 0x00000020);                          // ITCM region
    arm9.cp15.write(1, 0, 0, 0x00012078 | (1u << 16) | (1u << 18)); // control

    // Each mode's stack pointer, then start in System mode at the entry point.
    auto setup = [](ArmCpu& cpu, uint32_t entry, uint32_t sp_svc, uint32_t sp_irq, uint32_t sp_sys) {
        cpu.set_mode(Mode::Supervisor); cpu.r[13] = sp_svc;
        cpu.set_mode(Mode::Irq);        cpu.r[13] = sp_irq;
        cpu.set_mode(Mode::System);     cpu.r[13] = sp_sys;
        cpu.r[12] = cpu.r[14] = cpu.r[15] = entry;
    };
    setup(arm9, h.arm9.entry, 0x03003FC0, 0x03003F80, 0x03002F7C);
    setup(arm7, h.arm7.entry, 0x0380FFC0, 0x0380FF80, 0x0380FD80);

    // No BIOS yet: catch BIOS calls (SWI), report each one once, and skip it.
    // Step 3b/5 will either run a real BIOS dump or emulate the calls.
    auto swi_logger = [this](const char* cpu) {
        return [this, cpu](uint32_t number) {
            uint64_t key = (uint64_t(cpu[3]) << 40) | (1ull << 36) | number;
            if (logged_.insert(key).second && log_budget_-- > 0)
                std::fprintf(stderr, "[%s] BIOS call SWI 0x%02X isn't emulated yet (skipped)\n", cpu, number);
            return true;
        };
    };
    arm9.swi_hook = swi_logger("ARM9");
    arm7.swi_hook = swi_logger("ARM7");

    header = h;
    stop_reason.clear();
    stopped9_ = stopped7_ = false;
    frame_count = 0;
    rom_loaded_ = true;
    return "";
}

// ===========================================================================
// Running
// ===========================================================================
void Nds::run_frame() {
    if (!rom_loaded_) return;
    for (int line = 0; line < LINES_PER_FRAME; line++) {
        vcount_ = uint16_t(line);
        if (line == SCREEN_H) render_screens();  // VBlank starts: picture is finished
        // Take turns in small slices, so the two CPUs stay roughly in step.
        for (int done = 0; done < ARM9_STEPS_PER_LINE; done += 64) {
            run_cpu(arm9, stopped9_, "ARM9", 64);
            run_cpu(arm7, stopped7_, "ARM7", 32);
        }
    }
    frame_count++;
}

void Nds::run_cpu(ArmCpu& cpu, bool& stopped, const char* name, int steps) {
    if (stopped) return;
    const uint32_t exceptions_before = cpu.exception_count;
    bool ok = cpu.run(steps);
    // With no BIOS loaded, any exception (undefined instruction, bad memory
    // access) means the game crashed - stop and say where, rather than run
    // on through empty memory. (SWIs don't count: swi_hook handles them.)
    if (ok && cpu.exception_count == exceptions_before) return;
    char msg[160];
    if (!ok)
        std::snprintf(msg, sizeof msg, "%s stopped at 0x%08X: instruction 0x%08X isn't emulated",
                      name, cpu.r[15], cpu.last_opcode);
    else
        std::snprintf(msg, sizeof msg, "%s crashed: exception vector 0x%08X, coming from about 0x%08X",
                      name, cpu.last_exception_vector, cpu.last_exception_return);
    std::fprintf(stderr, "[%s] %s\n", name, msg);
    if (stop_reason.empty()) stop_reason = msg;
    stopped = true;
}

// ===========================================================================
// Display (Step 3a: only "VRAM display" mode - a plain 256x192 bitmap)
// ===========================================================================
void Nds::render_screens() {
    Framebuffer& a = (powcnt1_ & 0x8000) ? top_ : bottom_;  // POWCNT1 bit 15: A on top
    Framebuffer& b = (powcnt1_ & 0x8000) ? bottom_ : top_;
    render_engine_a(a);
    // Engine B (backgrounds/sprites only) arrives in Step 4.
    b.fill(((dispcnt_b_ >> 16) & 1) ? 0xFF000000u : 0xFFFFFFFFu);
}

void Nds::render_engine_a(Framebuffer& out) {
    switch ((dispcnt_a_ >> 16) & 3) {
    case 0:  // display off: the LCD shows white
        out.fill(0xFFFFFFFFu);
        break;
    case 2: {  // VRAM display: show bank A/B/C/D directly as a bitmap
        uint32_t bank = (dispcnt_a_ >> 18) & 3;
        if ((vramcnt_[bank] & 0x87) != 0x80) { out.fill(0xFF000000u); break; }  // not in LCDC mode
        const uint8_t* src = vram_[bank].data();
        for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
            out[i] = bgr555_to_argb(load<uint16_t>(src + i * 2));
        break;
    }
    default:  // 1 = backgrounds/sprites (Step 4), 3 = main RAM FIFO (later)
        out.fill(0xFF000000u);
        break;
    }
}

// ===========================================================================
// Memory map - ARM9
// ===========================================================================
//   0x00000000  ITCM (32 KB, mirrored)          0x05000000  palette (2 KB)
//   0x02000000  main RAM (4 MB, mirrored)       0x06000000  VRAM
//   0x03000000  shared WRAM (WRAMCNT)           0x07000000  OAM / sprites (2 KB)
//   0x04000000  I/O registers                   0x08000000  GBA slot
//   DTCM: wherever CP15 puts it (16 KB)         0xFFFF0000  BIOS (4 KB)
template <typename T> T Nds::read9(uint32_t addr) {
    addr &= ~uint32_t(sizeof(T) - 1);  // the bus ignores the low address bits
    const Cp15& cp = arm9.cp15;
    if (addr < cp.itcm_limit) return load<T>(&itcm_[addr & 0x7FFF]);
    if (addr - cp.dtcm_base < cp.dtcm_limit) return load<T>(&dtcm_[(addr - cp.dtcm_base) & 0x3FFF]);

    switch (addr >> 24) {
    case 0x02: return load<T>(&main_ram_[addr & 0x3FFFFF]);
    case 0x03: if (uint8_t* p = shared_wram9(addr)) return load<T>(p); return 0;
    case 0x04: {
        // Games poll VCOUNT and the buttons constantly: answer those directly.
        if (sizeof(T) == 2 && addr == 0x04000006) return T(vcount_);
        if (sizeof(T) == 2 && addr == 0x04000130) return T(~keys_ & 0x3FF);
        uint32_t v = 0;
        for (uint32_t i = 0; i < sizeof(T); i++) v |= uint32_t(io_read9(addr + i)) << (8 * i);
        return T(v);
    }
    case 0x05: return load<T>(&palette_[addr & 0x7FF]);
    case 0x06: if (uint8_t* p = vram9(addr)) return load<T>(p); return 0;
    case 0x07: return load<T>(&oam_[addr & 0x7FF]);
    case 0x08: case 0x09: case 0x0A: return T(~T(0));  // GBA slot: nothing inserted
    case 0xFF:
        if (addr >= 0xFFFF0000u && (addr & 0xFFFF) < 0x1000) return load<T>(&bios9_[addr & 0xFFF]);
        return 0;
    default: return 0;
    }
}

template <typename T> void Nds::write9(uint32_t addr, T value) {
    addr &= ~uint32_t(sizeof(T) - 1);
    const Cp15& cp = arm9.cp15;
    if (addr < cp.itcm_limit) { store<T>(&itcm_[addr & 0x7FFF], value); return; }
    if (addr - cp.dtcm_base < cp.dtcm_limit) { store<T>(&dtcm_[(addr - cp.dtcm_base) & 0x3FFF], value); return; }
    // Palette, VRAM and OAM ignore 8-bit writes from the ARM9 (hardware quirk).
    const bool byte = (sizeof(T) == 1);
    switch (addr >> 24) {
    case 0x02: store<T>(&main_ram_[addr & 0x3FFFFF], value); return;
    case 0x03: if (uint8_t* p = shared_wram9(addr)) store<T>(p, value); return;
    case 0x04:
        for (uint32_t i = 0; i < sizeof(T); i++) io_write9(addr + i, uint8_t(uint32_t(value) >> (8 * i)));
        return;
    case 0x05: if (!byte) store<T>(&palette_[addr & 0x7FF], value); return;
    case 0x06: if (!byte) if (uint8_t* p = vram9(addr)) store<T>(p, value); return;
    case 0x07: if (!byte) store<T>(&oam_[addr & 0x7FF], value); return;
    default: return;  // BIOS, GBA slot, unmapped: writes go nowhere
    }
}

// Shared WRAM: 32 KB that WRAMCNT splits between the CPUs.
//   0: all to ARM9   1: ARM9 2nd half, ARM7 1st half
//   2: ARM9 1st half, ARM7 2nd half   3: all to ARM7
uint8_t* Nds::shared_wram9(uint32_t addr) {
    switch (wramcnt_ & 3) {
    case 0: return &shared_wram_[addr & 0x7FFF];
    case 1: return &shared_wram_[0x4000 + (addr & 0x3FFF)];
    case 2: return &shared_wram_[addr & 0x3FFF];
    default: return nullptr;
    }
}

uint8_t* Nds::shared_wram7(uint32_t addr) {
    switch (wramcnt_ & 3) {
    case 0: return nullptr;  // ARM7 sees its own WRAM there instead
    case 1: return &shared_wram_[addr & 0x3FFF];
    case 2: return &shared_wram_[0x4000 + (addr & 0x3FFF)];
    default: return &shared_wram_[addr & 0x7FFF];
    }
}

// VRAM. Each bank can be "mapped" to different jobs by VRAMCNT. Step 3a
// handles the LCDC mapping (MST = 0): the bank appears at a fixed spot in
// 0x06800000 for the CPU to fill. Background/sprite mappings: Step 4.
uint8_t* Nds::vram9(uint32_t addr) {
    if ((addr & 0xFF800000u) == 0x06800000u) {
        uint32_t offset = addr & 0xFFFFF;
        for (size_t i = 0; i < vram_.size(); i++)
            if ((vramcnt_[i] & 0x87) == 0x80 && offset - VRAM_LCDC_OFFSET[i] < VRAM_SIZE[i])
                return &vram_[i][offset - VRAM_LCDC_OFFSET[i]];
        return nullptr;
    }
    unhandled("ARM9", "VRAM area (Step 4)", addr & 0xFFF00000u);
    return nullptr;
}

// ===========================================================================
// Memory map - ARM7
// ===========================================================================
//   0x00000000  BIOS (16 KB)        0x03800000  ARM7 WRAM (64 KB, mirrored)
//   0x02000000  main RAM (4 MB)     0x04000000  I/O registers
//   0x03000000  shared WRAM         0x06000000  VRAM banks C/D (Step 4)
template <typename T> T Nds::read7(uint32_t addr) {
    addr &= ~uint32_t(sizeof(T) - 1);
    switch (addr >> 24) {
    case 0x00: return addr < 0x4000 ? load<T>(&bios7_[addr]) : T(0);
    case 0x02: return load<T>(&main_ram_[addr & 0x3FFFFF]);
    case 0x03:
        if (addr < 0x03800000u)
            if (uint8_t* p = shared_wram7(addr)) return load<T>(p);
        return load<T>(&arm7_wram_[addr & 0xFFFF]);
    case 0x04: {
        if (sizeof(T) == 2 && addr == 0x04000006) return T(vcount_);
        if (sizeof(T) == 2 && addr == 0x04000130) return T(~keys_ & 0x3FF);
        uint32_t v = 0;
        for (uint32_t i = 0; i < sizeof(T); i++) v |= uint32_t(io_read7(addr + i)) << (8 * i);
        return T(v);
    }
    case 0x06: unhandled("ARM7", "VRAM (Step 4)", addr & 0xFFF00000u); return 0;
    case 0x08: case 0x09: case 0x0A: return T(~T(0));
    default: return 0;
    }
}

template <typename T> void Nds::write7(uint32_t addr, T value) {
    addr &= ~uint32_t(sizeof(T) - 1);
    switch (addr >> 24) {
    case 0x02: store<T>(&main_ram_[addr & 0x3FFFFF], value); return;
    case 0x03:
        if (addr < 0x03800000u)
            if (uint8_t* p = shared_wram7(addr)) { store<T>(p, value); return; }
        store<T>(&arm7_wram_[addr & 0xFFFF], value);
        return;
    case 0x04:
        for (uint32_t i = 0; i < sizeof(T); i++) io_write7(addr + i, uint8_t(uint32_t(value) >> (8 * i)));
        return;
    case 0x06: unhandled("ARM7", "VRAM (Step 4)", addr & 0xFFF00000u); return;
    default: return;
    }
}

// ===========================================================================
// I/O registers. Handled one byte at a time: a 32-bit write to 0x04000240
// is four byte writes (VRAMCNT A, B, C, D), just like on the hardware.
// ===========================================================================
void Nds::unhandled(const char* cpu, const char* what, uint32_t addr) {
    uint64_t key = (uint64_t(cpu[3]) << 40) | (uint64_t(what[0]) << 32) | (addr & ~3u);
    if (!logged_.insert(key).second) return;
    if (log_budget_ > 0)
        std::fprintf(stderr, "[%s] %s at 0x%08X isn't emulated yet\n", cpu, what, addr & ~3u);
    else if (log_budget_ == 0)
        std::fprintf(stderr, "(more unemulated hardware accesses not shown)\n");
    log_budget_--;
}

// Registers both CPUs have (each CPU has its own DISPSTAT settings).
uint8_t Nds::io_common_read(uint32_t addr, uint16_t dispstat, bool& handled) {
    handled = true;
    switch (addr) {
    case 0x04000004: case 0x04000005: {  // DISPSTAT
        uint16_t target = uint16_t((dispstat >> 8) | ((dispstat & 0x80) << 1));
        uint16_t v = dispstat & 0xFFB8;  // the settable bits
        if (vcount_ >= SCREEN_H && vcount_ != LINES_PER_FRAME - 1) v |= 1;  // in VBlank
        if (vcount_ == target) v |= 4;                                     // VCOUNT match
        return byte16(v, addr);
    }
    case 0x04000006: case 0x04000007: return byte16(vcount_, addr);       // VCOUNT
    case 0x04000130: case 0x04000131: return byte16(~keys_ & 0x3FF, addr); // KEYINPUT
    default: handled = false; return 0;
    }
}

uint8_t Nds::io_read9(uint32_t addr) {
    bool handled;
    uint8_t v = io_common_read(addr, dispstat9_, handled);
    if (handled) return v;
    switch (addr & ~3u) {
    case 0x04000000: return byte32(dispcnt_a_, addr);
    case 0x04001000: return byte32(dispcnt_b_, addr);
    case 0x04000208: return byte32(ime9_, addr);
    case 0x04000210: return byte32(ie9_, addr);
    case 0x04000214: return byte32(if9_, addr);
    case 0x04000240: return vramcnt_[addr & 3];          // VRAMCNT A-D
    case 0x04000244:
        if (addr == 0x04000247) return wramcnt_;
        return vramcnt_[4 + (addr & 3)];                 // VRAMCNT E-G
    case 0x04000248:
        if (addr <= 0x04000249) return vramcnt_[7 + (addr & 1)];  // VRAMCNT H-I
        break;
    case 0x04000304: return byte16(powcnt1_, addr);
    }
    unhandled("ARM9", "I/O read", addr);
    return 0;
}

void Nds::io_write9(uint32_t addr, uint8_t value) {
    switch (addr & ~3u) {
    case 0x04000000: set_byte32(dispcnt_a_, addr, value); return;
    case 0x04000004:
        if (addr == 0x04000004) { dispstat9_ = uint16_t((dispstat9_ & 0xFF00) | (value & 0xB8)); return; }
        if (addr == 0x04000005) { dispstat9_ = uint16_t((dispstat9_ & 0x00FF) | (value << 8)); return; }
        return;  // VCOUNT is read-only
    case 0x04001000: set_byte32(dispcnt_b_, addr, value); return;
    case 0x04000208: if (addr == 0x04000208) ime9_ = value & 1; return;
    case 0x04000210: set_byte32(ie9_, addr, value); return;
    case 0x04000214: if9_ &= ~(uint32_t(value) << (8 * (addr & 3))); return;  // write 1 to clear
    case 0x04000240: vramcnt_[addr & 3] = value; return;
    case 0x04000244:
        if (addr == 0x04000247) wramcnt_ = value & 3;
        else vramcnt_[4 + (addr & 3)] = value;
        return;
    case 0x04000248:
        if (addr <= 0x04000249) { vramcnt_[7 + (addr & 1)] = value; return; }
        break;
    case 0x04000304: set_byte16(powcnt1_, addr, value); powcnt1_ &= 0x820F; return;
    }
    unhandled("ARM9", "I/O write", addr);
}

uint8_t Nds::io_read7(uint32_t addr) {
    bool handled;
    uint8_t v = io_common_read(addr, dispstat7_, handled);
    if (handled) return v;
    switch (addr & ~3u) {
    case 0x04000134:
        if (addr >= 0x04000136) {  // EXTKEYIN: X, Y, and the pen / hinge
            uint32_t ext = 0x007F;  // bit 6 = 1: pen not touching; bit 7 = 0: lid open
            if (keys_ & KeyX) ext &= ~1u;
            if (keys_ & KeyY) ext &= ~2u;
            return byte16(ext, addr);
        }
        break;
    case 0x04000208: return byte32(ime7_, addr);
    case 0x04000210: return byte32(ie7_, addr);
    case 0x04000214: return byte32(if7_, addr);
    case 0x04000240: if (addr == 0x04000241) return wramcnt_; break;  // WRAMSTAT
    case 0x04000304: return byte16(powcnt2_, addr);
    }
    unhandled("ARM7", "I/O read", addr);
    return 0;
}

void Nds::io_write7(uint32_t addr, uint8_t value) {
    switch (addr & ~3u) {
    case 0x04000004:
        if (addr == 0x04000004) { dispstat7_ = uint16_t((dispstat7_ & 0xFF00) | (value & 0xB8)); return; }
        if (addr == 0x04000005) { dispstat7_ = uint16_t((dispstat7_ & 0x00FF) | (value << 8)); return; }
        return;
    case 0x04000208: if (addr == 0x04000208) ime7_ = value & 1; return;
    case 0x04000210: set_byte32(ie7_, addr, value); return;
    case 0x04000214: if7_ &= ~(uint32_t(value) << (8 * (addr & 3))); return;
    case 0x04000304: set_byte16(powcnt2_, addr, value); powcnt2_ &= 0x0003; return;
    }
    unhandled("ARM7", "I/O write", addr);
}

// The CPUs' buses just forward to the right memory map.
uint8_t  Arm9Bus::read8(uint32_t a)  { return nds_.read9<uint8_t>(a); }
uint16_t Arm9Bus::read16(uint32_t a) { return nds_.read9<uint16_t>(a); }
uint32_t Arm9Bus::read32(uint32_t a) { return nds_.read9<uint32_t>(a); }
void Arm9Bus::write8(uint32_t a, uint8_t v)   { nds_.write9<uint8_t>(a, v); }
void Arm9Bus::write16(uint32_t a, uint16_t v) { nds_.write9<uint16_t>(a, v); }
void Arm9Bus::write32(uint32_t a, uint32_t v) { nds_.write9<uint32_t>(a, v); }
uint8_t  Arm7Bus::read8(uint32_t a)  { return nds_.read7<uint8_t>(a); }
uint16_t Arm7Bus::read16(uint32_t a) { return nds_.read7<uint16_t>(a); }
uint32_t Arm7Bus::read32(uint32_t a) { return nds_.read7<uint32_t>(a); }
void Arm7Bus::write8(uint32_t a, uint8_t v)   { nds_.write7<uint8_t>(a, v); }
void Arm7Bus::write16(uint32_t a, uint16_t v) { nds_.write7<uint16_t>(a, v); }
void Arm7Bus::write32(uint32_t a, uint32_t v) { nds_.write7<uint32_t>(a, v); }

// The templates are written here, so tell the compiler which sizes to build.
template uint8_t  Nds::read9<uint8_t>(uint32_t);
template uint16_t Nds::read9<uint16_t>(uint32_t);
template uint32_t Nds::read9<uint32_t>(uint32_t);
template void Nds::write9<uint8_t>(uint32_t, uint8_t);
template void Nds::write9<uint16_t>(uint32_t, uint16_t);
template void Nds::write9<uint32_t>(uint32_t, uint32_t);
template uint8_t  Nds::read7<uint8_t>(uint32_t);
template uint16_t Nds::read7<uint16_t>(uint32_t);
template uint32_t Nds::read7<uint32_t>(uint32_t);
template void Nds::write7<uint8_t>(uint32_t, uint8_t);
template void Nds::write7<uint16_t>(uint32_t, uint16_t);
template void Nds::write7<uint32_t>(uint32_t, uint32_t);

}  // namespace ds
