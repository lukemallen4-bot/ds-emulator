#include "ds/nds.h"
#include "ds/hle_bios_stub.h"
#include <cstdio>
#include <algorithm>
#include <cstring>

namespace ds {

namespace {

// Read/write a little-endian value at a byte pointer. (memcpy is the safe
// C++ way to do an unaligned load; the compiler turns it into one move.)
template <typename T> T load(const uint8_t* p) { T v; std::memcpy(&v, p, sizeof(T)); return v; }
template <typename T> void store(uint8_t* p, T v) { std::memcpy(p, &v, sizeof(T)); }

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
    rebuild_vram_map();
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
    for (Engine& g : eng_) g = Engine{};
    vcount_ = 0; hblank_ = false;
    vramcnt_.fill(0); keys_ = 0;
    rebuild_vram_map();
    for (CpuHw& h : hw_) h = CpuHw{};
    romctrl_ = 0; auxspicnt_ = 0; cart_cmd_.fill(0); cart_data_.clear(); cart_pos_ = 0;
    math_ = MathUnit{}; io_trace_pos_.fill(0); fifo_trace_pos_.fill(0); pc_sample_pos_ = 0;
    spicnt_ = 0; spidata_ = 0; pm_ = fw_ = SpiChip{}; fw_write_enable_ = false; tsc_pos_ = 0; tsc_result_ = 0;
    pm_regs_.fill(0);
    pm_regs_[0] = 0x0D;                      // power control: sound on, both backlights on
    touch_down_ = false; auxspidata_ = 0; save_guessed_ = false;
    logged_.clear(); log_budget_ = 60;
    arm9.halted = arm7.halted = false;
    intr_waiting_[0] = intr_waiting_[1] = false;
    wait_loop_active_[0] = wait_loop_active_[1] = false;
    arm9.irq_line = arm9.wake_line = arm7.irq_line = arm7.wake_line = false;

    // Our replacement BIOS: exception vectors + IRQ dispatcher (the BIOS
    // calls themselves are done in C++ - see hle_bios.cpp).
    std::fill(bios9_.begin(), bios9_.end(), 0);
    std::fill(bios7_.begin(), bios7_.end(), 0);
    std::memcpy(bios9_.data(), HLE_BIOS9_STUB, sizeof HLE_BIOS9_STUB);
    std::memcpy(bios7_.data(), HLE_BIOS7_STUB, sizeof HLE_BIOS7_STUB);
    rom_ = rom;
    arm9.reset(0xFFFF0000);  // ARM9 BIOS lives at the top of memory
    arm7.reset(0x00000000);

    // What the firmware leaves behind: shared WRAM given to the ARM7,
    // both screens powered with engine A on the top screen.
    wramcnt_ = 3;
    powcnt1_ = 0x820F;
    powcnt2_ = 0x0001;
    exmemcnt_ = 0x6000;           // ARM9 owns the cartridge slot
    postflg_[0] = postflg_[1] = 1;  // "boot finished"

    // Copy each CPU's program from the file into RAM.
    for (uint32_t i = 0; i < h.arm9.size; i++)
        write9<uint8_t>(h.arm9.ram_address + i, rom[h.arm9.rom_offset + i]);
    for (uint32_t i = 0; i < h.arm7.size; i++)
        write7<uint8_t>(h.arm7.ram_address + i, rom[h.arm7.rom_offset + i]);

    // The "secure area": the first 2 KB of ARM9 code (ROM 0x4000-0x47FF).
    // On the cartridge it's encrypted and the BIOS decrypts it while
    // booting; most dumps have it decrypted already. Decrypted, it starts
    // with the text "encryObj", which the BIOS swaps for two "undefined
    // instruction" words (E7FFDEFF) - we do the same.
    secure_area_note_.clear();
    if (h.arm9.rom_offset == 0x4000 && rom.size() >= 0x4800) {
        static constexpr char MARK[] = "encryObj";
        const uint32_t first = uint32_t(rom[0x4000]) | (rom[0x4001] << 8) | (rom[0x4002] << 16) | (uint32_t(rom[0x4003]) << 24);
        if (std::memcmp(&rom[0x4000], MARK, 8) == 0) {
            write9<uint32_t>(h.arm9.ram_address, 0xE7FFDEFF);
            write9<uint32_t>(h.arm9.ram_address + 4, 0xE7FFDEFF);
            secure_area_note_ = "secure area: decrypted (ok)";
        } else if (first == 0xE7FFDEFF) {
            secure_area_note_ = "secure area: decrypted (ok)";
        } else if (std::all_of(rom.begin() + 0x4000, rom.begin() + 0x4800, [](uint8_t b) { return b == 0; })) {
            secure_area_note_ = "secure area: blank (homebrew-style, ok)";
        } else {
            secure_area_note_ = "secure area: STILL ENCRYPTED - the first 2 KB of the game's code is scrambled; "
                                "this dump needs decrypting before direct boot can run it";
        }
    }

    // The BIOS leaves a copy of the cartridge header near the top of main
    // RAM, plus the cartridge chip ID. Games read these.
    for (uint32_t i = 0; i < 0x170; i++) write9<uint8_t>(0x027FFE00 + i, rom[i]);
    for (uint32_t addr : { 0x027FF800u, 0x027FF804u, 0x027FFC00u, 0x027FFC04u })
        write9<uint32_t>(addr, 0x00001FC2);  // chip ID (a typical value)
    write9<uint16_t>(0x027FF808, h.header_crc);
    write9<uint16_t>(0x027FFC08, h.header_crc);
    write9<uint16_t>(0x027FFC10, 0x5835);
    write9<uint16_t>(0x027FFC40, 0x0001);    // "booted from cartridge"

    // The firmware's user settings (name, language, touchscreen calibration).
    // The BIOS copies them to RAM at 0x027FFC80, and games can also read
    // them from the firmware chip over SPI (nds_spi.cpp) - so both get them.
    std::array<uint8_t, 0x70> us{};
    auto put16 = [&](size_t off, uint16_t v) { us[off] = uint8_t(v); us[off + 1] = uint8_t(v >> 8); };
    put16(0x00, 5);                                     // settings version
    us[0x02] = 4;                                       // favourite colour
    us[0x03] = 1; us[0x04] = 1;                         // birthday: 1 Jan
    const char name[] = "DS";
    for (size_t i = 0; i < 2; i++) put16(0x06 + i * 2, uint16_t(name[i]));
    put16(0x1A, 2);                                     // name length
    // Touchscreen calibration: two reference points (raw ADC value -> pixel).
    put16(0x58, 0x0200); put16(0x5A, 0x0200); us[0x5C] = 0x20; us[0x5D] = 0x20;
    put16(0x5E, 0x0E00); put16(0x60, 0x0800); us[0x62] = 0xE0; us[0x63] = 0xA0;
    put16(0x64, 0x0001);                                // language: English
    for (uint32_t i = 0; i < us.size(); i++) write9<uint8_t>(0x027FFC80 + i, us[i]);
    build_firmware(us.data());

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

    // BIOS calls go to our C++ versions.
    arm9.swi_hook = [this](uint32_t n) { return hle_swi(0, n); };
    arm7.swi_hook = [this](uint32_t n) { return hle_swi(1, n); };

    header = h;
    choose_save_type();   // a blank save chip; the front end then loads the .sav file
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
        start_line(line);
        // Run the line in small slices, taking turns, so the two CPUs (and
        // the timers) stay roughly in step with each other.
        for (int slice = 0; slice < SLICES_PER_LINE; slice++) {
            if (slice == HBLANK_SLICE) {  // HBlank: the end-of-line pause
                if (line < SCREEN_H) { render_line(0, line); render_line(1, line); }
                hblank_ = true;
                for (int c = 0; c < 2; c++)
                    if (hw_[c].dispstat & 0x10) raise_irq(c, IrqHBlank);
                if (line < SCREEN_H) trigger_dma(0, DmaTiming::HBlank);
            }
            run_cpu(arm9, stopped9_, "ARM9", ARM9_STEPS_PER_SLICE);
            run_cpu(arm7, stopped7_, "ARM7", ARM7_STEPS_PER_SLICE);
            pc_samples_[0][pc_sample_pos_ & 4095] = arm9.r[15];   // for debug_report
            pc_samples_[1][pc_sample_pos_ & 4095] = arm7.r[15];
            pc_sample_pos_++;
            // Share the line's 2130 bus cycles out evenly over the slices.
            uint32_t cycles = uint32_t(CYCLES_PER_LINE * (slice + 1) / SLICES_PER_LINE -
                                       CYCLES_PER_LINE * slice / SLICES_PER_LINE);
            run_timers(0, cycles);
            run_timers(1, cycles);
        }
    }
    frame_count++;
}

// Things that happen as each new scanline starts.
void Nds::start_line(int line) {
    vcount_ = uint16_t(line);
    hblank_ = false;
    for (int c = 0; c < 2; c++) {
        uint16_t ds = hw_[c].dispstat;
        uint16_t target = uint16_t((ds >> 8) | ((ds & 0x80) << 1));
        if ((ds & 0x20) && line == target) raise_irq(c, IrqVCount);
    }
    if (line == 0)  // new frame: affine backgrounds restart from their set position
        for (int e = 0; e < 2; e++) { reload_affine_refs(e, 0); reload_affine_refs(e, 1); }
    if (line == SCREEN_H) {  // VBlank starts: the picture is finished
        for (int c = 0; c < 2; c++) {
            if (hw_[c].dispstat & 0x08) raise_irq(c, IrqVBlank);
            trigger_dma(c, DmaTiming::VBlank);
        }
    }
}

void Nds::run_cpu(ArmCpu& cpu, bool& stopped, const char* name, int steps) {
    if (stopped) return;
    const uint32_t faults_before = cpu.fault_count;
    bool ok = cpu.run(steps);
    // An undefined instruction or abort means the game crashed - stop and
    // say where, rather than run on through the BIOS's dead-end handler.
    if (ok && cpu.fault_count == faults_before) return;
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
        T v;
        if (!io_read_special<T>(0, addr, v)) {
            uint32_t bytes = 0;
            for (uint32_t i = 0; i < sizeof(T); i++) bytes |= uint32_t(io_read(0, addr + i)) << (8 * i);
            v = T(bytes);
        }
        note_io_read(0, addr, uint32_t(v));
        return v;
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
        if (io_write_special<T>(0, addr, value)) return;
        for (uint32_t i = 0; i < sizeof(T); i++) io_write(0, addr + i, uint8_t(uint32_t(value) >> (8 * i)));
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

// VRAM. VRAMCNT "maps" each bank to a job (see rebuild_vram_map in
// nds_gfx.cpp). The CPU sees each job's area at its own address:
//   0x06000000 engine A backgrounds   0x06400000 engine A sprites
//   0x06200000 engine B backgrounds   0x06600000 engine B sprites
//   0x06800000 "LCDC": every bank at a fixed spot, for plain CPU access
uint8_t* Nds::vram9(uint32_t addr) {
    if ((addr & 0xFF800000u) == 0x06800000u) {
        uint32_t offset = addr & 0xFFFFF;
        for (size_t i = 0; i < vram_.size(); i++)
            if ((vramcnt_[i] & 0x87) == 0x80 && offset - VRAM_LCDC_OFFSET[i] < VRAM_SIZE[i])
                return &vram_[i][offset - VRAM_LCDC_OFFSET[i]];
        return nullptr;
    }
    static constexpr VramRegion REGION[4] = { VramBgA, VramBgB, VramObjA, VramObjB };
    const auto& pages = vram_map_[REGION[(addr >> 21) & 3]];
    const VramPage& page = pages[(addr >> 14) & (pages.size() - 1)];
    return page.count ? page.banks[0] + (addr & 0x3FFF) : nullptr;  // (CPU uses the first bank if several overlap)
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
        T v;
        if (!io_read_special<T>(1, addr, v)) {
            uint32_t bytes = 0;
            for (uint32_t i = 0; i < sizeof(T); i++) bytes |= uint32_t(io_read(1, addr + i)) << (8 * i);
            v = T(bytes);
        }
        note_io_read(1, addr, uint32_t(v));
        return v;
    }
    case 0x06: {  // banks C/D, when VRAMCNT gives them to the ARM7
        const VramPage& page = vram_map_[VramArm7][(addr >> 14) & (vram_map_[VramArm7].size() - 1)];
        return page.count ? load<T>(page.banks[0] + (addr & 0x3FFF)) : T(0);
    }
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
        if (io_write_special<T>(1, addr, value)) return;
        for (uint32_t i = 0; i < sizeof(T); i++) io_write(1, addr + i, uint8_t(uint32_t(value) >> (8 * i)));
        return;
    case 0x06: {
        const VramPage& page = vram_map_[VramArm7][(addr >> 14) & (vram_map_[VramArm7].size() - 1)];
        if (page.count) store<T>(page.banks[0] + (addr & 0x3FFF), value);
        return;
    }
    default: return;
    }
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
