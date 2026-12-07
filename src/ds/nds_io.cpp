// I/O registers (0x04000000): how the CPUs talk to the rest of the DS.
// Interrupts, timers, DMA, the IPC mailbox between the CPUs, and the
// cartridge. Most registers are handled one byte at a time - a 32-bit
// write to 0x04000240 is four byte writes (VRAMCNT A, B, C, D), just like
// on the hardware. A few (FIFOs, data ports) need the whole access at once.
// c = 0 for the ARM9, 1 for the ARM7.

#include "ds/nds.h"
#include <climits>
#include <cstdio>

namespace ds {

namespace {

// One byte of a register, given the byte's address.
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

const char* cpu_name(int c) { return c == 0 ? "ARM9" : "ARM7"; }

// Registers that every game touches but that later steps will implement
// (graphics, 3D, sound, Wi-Fi...). Stored quietly instead of logged, so the
// log shows the more surprising things.
bool quiet_register(int c, uint32_t a) {
    if (c == 0) {
        if (a >= 0x04000320 && a < 0x040006A4) return true;   // 3D engine
        if (a >= 0x040000E0 && a < 0x040000F0) return true;   // DMA fill values
    } else {
        if (a >= 0x04000400 && a < 0x04000520) return true;   // sound
        if (a >= 0x04800000 && a < 0x04810000) return true;   // Wi-Fi
        if (a >= 0x04000138 && a < 0x0400013C) return true;   // real-time clock
    }
    return (a >= 0x04000132 && a < 0x04000136);              // KEYCNT, RCNT
}

}  // namespace

void Nds::unhandled(int c, const char* what, uint32_t addr) {
    uint64_t key = (uint64_t(c) << 40) | (uint64_t(what[0]) << 32) | (addr & ~3u);
    if (!logged_.insert(key).second) return;
    if (log_budget_ > 0)
        std::fprintf(stderr, "[%s] %s at 0x%08X isn't emulated yet\n", cpu_name(c), what, addr & ~3u);
    else if (log_budget_ == 0)
        std::fprintf(stderr, "(more unemulated hardware accesses not shown)\n");
    log_budget_--;
}

// ===========================================================================
// Interrupts. A device "raises" an interrupt by setting its bit in IF.
// The CPU gets interrupted if that bit is also enabled in IE and the master
// switch IME is on - and the CPU's own I flag allows it (see ArmCpu::step).
// ===========================================================================
void Nds::raise_irq(int c, int bit) {
    hw_[c].iflags |= 1u << bit;
    update_irq(c);
}

void Nds::update_irq(int c) {
    uint32_t pending = hw_[c].ie & hw_[c].iflags;
    cpu(c).wake_line = pending != 0;
    cpu(c).irq_line = (hw_[c].ime & 1) && pending != 0;
}

// ===========================================================================
// Timers: four 16-bit counters per CPU, clocked from the 33 MHz bus clock
// divided by 1, 64, 256 or 1024. When one overflows it reloads, can raise
// an interrupt, and can tick the next timer ("count-up" chaining).
// ===========================================================================
void Nds::run_timers(int c, uint32_t cycles) {
    static constexpr uint32_t SHIFT[4] = { 0, 6, 8, 10 };  // divide by 1, 64, 256, 1024
    for (int t = 0; t < 4; t++) {
        Timer& tm = hw_[c].timers[size_t(t)];
        if (!(tm.control & 0x80)) continue;            // not running
        if (t > 0 && (tm.control & 0x04)) continue;    // count-up: driven by timer t-1
        uint32_t shift = SHIFT[tm.control & 3];
        tm.sub += cycles;
        uint32_t ticks = tm.sub >> shift;
        tm.sub &= (1u << shift) - 1;
        if (ticks) timer_tick(c, t, ticks);
    }
}

void Nds::timer_tick(int c, int t, uint32_t ticks) {
    Timer& tm = hw_[c].timers[size_t(t)];
    uint32_t value = tm.counter + ticks;
    uint32_t overflows = 0;
    while (value >= 0x10000) {  // overflow: start again from the reload value
        value = value - 0x10000 + tm.reload;
        overflows++;
    }
    tm.counter = uint16_t(value);
    if (!overflows) return;
    if (tm.control & 0x40) raise_irq(c, IrqTimer0 + t);
    if (t < 3) {
        Timer& next = hw_[c].timers[size_t(t + 1)];
        if ((next.control & 0x84) == 0x84) timer_tick(c, t + 1, overflows);  // running + count-up
    }
}

// ===========================================================================
// DMA: copies memory without the CPU, either straight away or when
// something happens (VBlank, HBlank, the cartridge has data ready...).
// Four channels per CPU.
// ===========================================================================
Nds::DmaTiming Nds::dma_timing(int c, int ch) const {
    uint32_t cnt = hw_[c].dma[size_t(ch)].cnt;
    if (c == 0) {
        static constexpr DmaTiming ARM9[8] = { DmaTiming::Immediate, DmaTiming::VBlank, DmaTiming::HBlank,
            DmaTiming::DisplayStart, DmaTiming::MainMemDisplay, DmaTiming::Cart, DmaTiming::GbaCart,
            DmaTiming::GeometryFifo };
        return ARM9[(cnt >> 27) & 7];
    }
    static constexpr DmaTiming ARM7[4] = { DmaTiming::Immediate, DmaTiming::VBlank, DmaTiming::Cart,
        DmaTiming::Wifi };
    return ARM7[(cnt >> 28) & 3];
}

namespace {
uint32_t dma_count(int c, int ch, uint32_t cnt) {
    if (c == 0) { uint32_t n = cnt & 0x1FFFFF; return n ? n : 0x200000; }
    uint32_t mask = (ch == 3) ? 0xFFFF : 0x3FFF;
    uint32_t n = cnt & mask;
    return n ? n : mask + 1;
}
}  // namespace

void Nds::dma_control_written(int c, int ch, uint32_t old_cnt) {
    Dma& d = hw_[c].dma[size_t(ch)];
    if ((old_cnt & 0x80000000u) || !(d.cnt & 0x80000000u)) return;  // only on switch-on
    d.src = d.sad;
    d.dst = d.dad;
    d.count = dma_count(c, ch, d.cnt);
    switch (dma_timing(c, ch)) {
    case DmaTiming::Immediate:
        run_dma(c, ch);
        break;
    case DmaTiming::Cart:  // the cartridge may already have data waiting
        if (c == cart_owner())
            while (cart_pos_ < cart_data_.size() && (d.cnt & 0x80000000u)) {
                size_t before = cart_pos_;
                run_dma(c, ch);
                if (cart_pos_ == before) break;
            }
        break;
    case DmaTiming::VBlank: case DmaTiming::HBlank:
        break;  // run later by trigger_dma
    default:
        unhandled(c, "DMA start mode (later step)", 0x040000B8 + 12 * uint32_t(ch));
        break;
    }
}

void Nds::trigger_dma(int c, DmaTiming when) {
    for (int ch = 0; ch < 4; ch++)
        if ((hw_[c].dma[size_t(ch)].cnt & 0x80000000u) && dma_timing(c, ch) == when) run_dma(c, ch);
}

void Nds::run_dma(int c, int ch) {
    Dma& d = hw_[c].dma[size_t(ch)];
    const uint32_t cnt = d.cnt;
    const bool words = cnt & (1u << 26);
    const uint32_t unit = words ? 4 : 2;
    const uint32_t dst_ctl = (cnt >> 21) & 3, src_ctl = (cnt >> 23) & 3;
    // 0 = increment, 1 = decrement, 2 = fixed, 3 = increment then reload (dest only)
    auto step = [unit](uint32_t ctl) { return ctl == 1 ? 0u - unit : ctl == 2 ? 0u : unit; };
    const uint32_t dst_step = step(dst_ctl), src_step = step(src_ctl);

    for (uint32_t i = 0; i < d.count; i++) {
        if (words) write<uint32_t>(c, d.dst & ~3u, read<uint32_t>(c, d.src & ~3u));
        else write<uint16_t>(c, d.dst & ~1u, read<uint16_t>(c, d.src & ~1u));
        d.src += src_step;
        d.dst += dst_step;
    }

    // "Repeat" channels stay armed for the next VBlank/HBlank/etc.
    if ((cnt & (1u << 25)) && dma_timing(c, ch) != DmaTiming::Immediate) {
        d.count = dma_count(c, ch, cnt);
        if (dst_ctl == 3) d.dst = d.dad;
    } else {
        d.cnt &= ~0x80000000u;
    }
    if (cnt & (1u << 30)) raise_irq(c, IrqDma0 + ch);
}

// ===========================================================================
// IPC: the CPUs' mailbox. IPCSYNC passes 4 bits each way (and can poke the
// other CPU with an interrupt). The FIFO passes 32-bit words, up to 16
// queued in each direction.
// ===========================================================================
void Nds::fifo_send(int c, uint32_t value) {
    CpuHw& me = hw_[size_t(c)];
    CpuHw& other = hw_[size_t(1 - c)];
    if (!(me.fifocnt & 0x8000)) return;           // FIFOs switched off
    fifo_trace_[size_t(c)][fifo_trace_pos_[size_t(c)]++ & 15] = value;   // for debug_report
    if (other.fifo_in.size() >= 16) { me.fifo_error = true; return; }
    other.fifo_in.push_back(value);
    if (other.fifo_in.size() == 1 && (other.fifocnt & 0x0400)) raise_irq(1 - c, IrqIpcRecvNotEmpty);
}

uint32_t Nds::fifo_receive(int c) {
    CpuHw& me = hw_[size_t(c)];
    CpuHw& other = hw_[size_t(1 - c)];
    if (!(me.fifocnt & 0x8000)) return me.fifo_last;
    if (me.fifo_in.empty()) { me.fifo_error = true; return me.fifo_last; }
    me.fifo_last = me.fifo_in.front();
    me.fifo_in.pop_front();
    if (me.fifo_in.empty() && (other.fifocnt & 0x0004)) raise_irq(1 - c, IrqIpcSendEmpty);
    return me.fifo_last;
}

// ===========================================================================
// Cartridge. The game sends an 8-byte command, then reads the answer 4
// bytes at a time from 0x04100010 (often with DMA). On a real cartridge
// these transfers are encrypted; since we play both sides, we skip that.
//   B7 aaaaaaaa 000000   read 0x200 bytes of the game from address a
//   B8 00000000 000000   read the cartridge chip ID
// ===========================================================================
void Nds::cart_start() {
    const uint32_t size_code = (romctrl_ >> 24) & 7;
    const uint32_t length = size_code == 0 ? 0 : size_code == 7 ? 4 : (0x100u << size_code);
    cart_data_.assign(length, 0xFF);
    cart_pos_ = 0;

    switch (cart_cmd_[0]) {
    case 0xB7: {
        uint32_t addr = (uint32_t(cart_cmd_[1]) << 24) | (cart_cmd_[2] << 16) | (cart_cmd_[3] << 8) | cart_cmd_[4];
        if (addr < 0x8000) addr = 0x8000 + (addr & 0x1FF);  // the secure area can't be re-read
        for (uint32_t i = 0; i < length; i++) {
            uint32_t at = (addr & ~0xFFFu) | ((addr + i) & 0xFFFu);  // wraps within 4 KB pages
            cart_data_[i] = at < rom_.size() ? rom_[at] : 0xFF;
        }
        break;
    }
    case 0xB8: {
        static constexpr uint8_t CHIP_ID[4] = { 0xC2, 0x1F, 0x00, 0x00 };
        for (uint32_t i = 0; i < length; i++) cart_data_[i] = CHIP_ID[i & 3];
        break;
    }
    case 0x00:  // header (used before the cartridge is switched to "game" mode)
        for (uint32_t i = 0; i < length; i++) cart_data_[i] = rom_[i & 0xFFF];
        break;
    default:
        break;  // dummy / unknown commands read back 0xFF
    }

    const int owner = cart_owner();
    if (length == 0) {
        romctrl_ &= ~0x80000000u;
        if (auxspicnt_ & 0x4000) raise_irq(owner, IrqCartDone);
        return;
    }
    romctrl_ |= 0x00800000u;  // "data ready"
    // A DMA channel in cartridge mode collects the words as they arrive.
    while (cart_pos_ < cart_data_.size()) {
        size_t before = cart_pos_;
        trigger_dma(owner, DmaTiming::Cart);
        if (cart_pos_ == before) break;  // nobody's collecting: the CPU will read them
    }
}

uint32_t Nds::cart_read_word() {
    if (cart_pos_ + 4 > cart_data_.size()) return 0xFFFFFFFFu;
    uint32_t v = uint32_t(cart_data_[cart_pos_]) | (cart_data_[cart_pos_ + 1] << 8) |
                 (cart_data_[cart_pos_ + 2] << 16) | (uint32_t(cart_data_[cart_pos_ + 3]) << 24);
    cart_pos_ += 4;
    if (cart_pos_ >= cart_data_.size()) {  // transfer finished
        romctrl_ &= ~(0x80000000u | 0x00800000u);
        if (auxspicnt_ & 0x4000) raise_irq(cart_owner(), IrqCartDone);
    }
    return v;
}

// ===========================================================================
// Maths unit (ARM9). The ARM has no divide instruction, so the DS has a
// hardware divider and square root next to the CPU. Games write the inputs
// and read the answer - NitroSDK uses it for every division.
//   0x280 DIVCNT   mode: 0 = 32/32 bit, 1 = 64/32, 2 = 64/64; bit 14 = divided by 0
//   0x290 numerator (64)   0x298 denominator (64)
//   0x2A0 quotient (64)    0x2A8 remainder (64)
//   0x2B0 SQRTCNT  mode: 0 = 32-bit input, 1 = 64-bit
//   0x2B4 square root (32) 0x2B8 input (64)
// ===========================================================================
void Nds::run_divider() {
    MathUnit& m = math_;
    const uint32_t mode = m.divcnt & 3;
    // 32-bit modes only look at the low halves (as signed numbers).
    const int64_t num = mode == 0 ? int64_t(int32_t(m.numer)) : int64_t(m.numer);
    const int64_t den = mode == 2 ? int64_t(m.denom) : int64_t(int32_t(m.denom));
    if (m.denom == 0) m.divcnt |= 0x4000; else m.divcnt &= ~0x4000;
    if (den == 0) {            // what the hardware gives: +-1, remainder = numerator
        m.quot = num < 0 ? 1 : uint64_t(-1);
        if (mode == 0) m.quot = num < 0 ? 0xFFFFFFFF00000001ull : 0x00000000FFFFFFFFull;
        m.rem = uint64_t(num);
    } else if (num == INT64_MIN && den == -1) {   // too big to fit: wraps
        m.quot = uint64_t(num);
        m.rem = 0;
    } else if (mode == 0 && num == INT32_MIN && den == -1) {
        m.quot = 0x80000000ull;
        m.rem = 0;
    } else {
        m.quot = uint64_t(num / den);
        m.rem = uint64_t(num % den);
    }
}

void Nds::run_sqrt() {
    MathUnit& m = math_;
    uint64_t v = (m.sqrtcnt & 1) ? m.sqrt_param : (m.sqrt_param & 0xFFFFFFFFu);
    // Integer square root, bit by bit (exact; floating point isn't for 64-bit values).
    uint64_t result = 0, bit = 1ull << 62;
    while (bit > v) bit >>= 2;
    while (bit) {
        if (v >= result + bit) { v -= result + bit; result = (result >> 1) + bit; }
        else result >>= 1;
        bit >>= 2;
    }
    m.sqrt_result = uint32_t(result);
}

bool Nds::math_read(uint32_t addr, uint8_t& out) const {
    const MathUnit& m = math_;
    auto b64 = [&](uint64_t v, uint32_t base) { return uint8_t(v >> (8 * (addr - base))); };
    if (addr >= 0x04000280 && addr < 0x04000282) { out = byte16(m.divcnt, addr); return true; }
    if (addr >= 0x04000290 && addr < 0x04000298) { out = b64(m.numer, 0x04000290); return true; }
    if (addr >= 0x04000298 && addr < 0x040002A0) { out = b64(m.denom, 0x04000298); return true; }
    if (addr >= 0x040002A0 && addr < 0x040002A8) { out = b64(m.quot, 0x040002A0); return true; }
    if (addr >= 0x040002A8 && addr < 0x040002B0) { out = b64(m.rem, 0x040002A8); return true; }
    if (addr >= 0x040002B0 && addr < 0x040002B2) { out = byte16(m.sqrtcnt, addr); return true; }
    if (addr >= 0x040002B4 && addr < 0x040002B8) { out = byte32(m.sqrt_result, addr); return true; }
    if (addr >= 0x040002B8 && addr < 0x040002C0) { out = b64(m.sqrt_param, 0x040002B8); return true; }
    if (addr >= 0x04000280 && addr < 0x040002C0) { out = 0; return true; }
    return false;
}

bool Nds::math_write(uint32_t addr, uint8_t v) {
    MathUnit& m = math_;
    auto set64 = [&](uint64_t& reg, uint32_t base) {
        const uint32_t shift = 8 * (addr - base);
        reg = (reg & ~(0xFFull << shift)) | (uint64_t(v) << shift);
    };
    if (addr == 0x04000280) { m.divcnt = uint16_t((m.divcnt & 0xFF00) | (v & 3)); run_divider(); return true; }
    if (addr >= 0x04000290 && addr < 0x04000298) { set64(m.numer, 0x04000290); run_divider(); return true; }
    if (addr >= 0x04000298 && addr < 0x040002A0) { set64(m.denom, 0x04000298); run_divider(); return true; }
    if (addr == 0x040002B0) { m.sqrtcnt = v & 1; run_sqrt(); return true; }
    if (addr >= 0x040002B8 && addr < 0x040002C0) { set64(m.sqrt_param, 0x040002B8); run_sqrt(); return true; }
    return addr >= 0x04000280 && addr < 0x040002C0;   // results, unused bytes: read-only
}

// ===========================================================================
// Accesses that must be handled whole, not byte by byte.
// ===========================================================================
template <typename T> bool Nds::io_read_special(int c, uint32_t addr, T& out) {
    switch (addr) {
    case 0x04000006: out = T(vcount_); return true;              // polled constantly
    case 0x04000130: out = T(~keys_ & 0x3FF); return true;
    case 0x04100000: out = T(fifo_receive(c)); return true;      // IPC FIFO: one word per read
    case 0x04100010: out = T(cart_read_word()); return true;     // cartridge data port
    default: return false;
    }
}

template <typename T> bool Nds::io_write_special(int c, uint32_t addr, T value) {
    if ((addr & ~3u) == 0x04000188) { fifo_send(c, uint32_t(value)); return true; }  // IPC FIFO
    return false;
}

template bool Nds::io_read_special<uint8_t>(int, uint32_t, uint8_t&);
template bool Nds::io_read_special<uint16_t>(int, uint32_t, uint16_t&);
template bool Nds::io_read_special<uint32_t>(int, uint32_t, uint32_t&);
template bool Nds::io_write_special<uint8_t>(int, uint32_t, uint8_t);
template bool Nds::io_write_special<uint16_t>(int, uint32_t, uint16_t);
template bool Nds::io_write_special<uint32_t>(int, uint32_t, uint32_t);

// ===========================================================================
// Byte-sized register reads and writes.
// ===========================================================================
uint8_t Nds::io_read(int c, uint32_t addr) {
    CpuHw& h = hw_[size_t(c)];
    const CpuHw& other = hw_[size_t(1 - c)];

    if (addr >= 0x040000B0 && addr < 0x040000E0) {           // DMA registers
        const Dma& d = h.dma[(addr - 0x040000B0) / 12];
        switch ((addr - 0x040000B0) % 12 / 4) {
        case 0: return byte32(d.sad, addr);
        case 1: return byte32(d.dad, addr);
        default: return byte32(d.cnt, addr);
        }
    }
    if (addr >= 0x04000100 && addr < 0x04000110) {           // timers
        const Timer& t = h.timers[(addr - 0x04000100) / 4];
        return (addr & 2) ? (addr & 1 ? 0 : t.control) : byte16(t.counter, addr);
    }

    switch (addr) {
    case 0x04000004: case 0x04000005: {                      // DISPSTAT
        uint16_t target = uint16_t((h.dispstat >> 8) | ((h.dispstat & 0x80) << 1));
        uint16_t v = h.dispstat & 0xFFB8;
        if (vcount_ >= SCREEN_H && vcount_ != LINES_PER_FRAME - 1) v |= 1;  // VBlank
        if (hblank_) v |= 2;                                                 // HBlank
        if (vcount_ == target) v |= 4;                                       // VCOUNT match
        return byte16(v, addr);
    }
    case 0x04000006: case 0x04000007: return byte16(vcount_, addr);
    case 0x04000130: case 0x04000131: return byte16(~keys_ & 0x3FF, addr);
    case 0x04000180: case 0x04000181: {                      // IPCSYNC
        uint16_t v = uint16_t(h.ipcsync | ((other.ipcsync >> 8) & 0xF));
        return byte16(v, addr);
    }
    case 0x04000184: case 0x04000185: {                      // IPCFIFOCNT
        uint16_t v = h.fifocnt & 0x8404;
        if (other.fifo_in.empty()) v |= 0x0001;              // send FIFO empty
        if (other.fifo_in.size() >= 16) v |= 0x0002;         // send FIFO full
        if (h.fifo_in.empty()) v |= 0x0100;                  // receive FIFO empty
        if (h.fifo_in.size() >= 16) v |= 0x0200;             // receive FIFO full
        if (h.fifo_error) v |= 0x4000;
        return byte16(v, addr);
    }
    case 0x040001A0: case 0x040001A1: return byte16(auxspicnt_, addr);
    case 0x040001A2: return auxspidata_;                     // save chip's answer
    case 0x040001A3: return 0;
    case 0x040001A4: case 0x040001A5: case 0x040001A6: case 0x040001A7: return byte32(romctrl_, addr);
    case 0x04000204: case 0x04000205: return byte16(exmemcnt_, addr);
    case 0x04000208: case 0x04000209: case 0x0400020A: case 0x0400020B: return byte32(h.ime, addr);
    case 0x04000210: case 0x04000211: case 0x04000212: case 0x04000213: return byte32(h.ie, addr);
    case 0x04000214: case 0x04000215: case 0x04000216: case 0x04000217: return byte32(h.iflags, addr);
    case 0x04000300: return postflg_[c];
    case 0x04000301: case 0x04000302: case 0x04000303: return 0;   // (ARM7: HALTCNT reads 0)
    }

    if (c == 0) {
        // 2D engine registers (DISPSTAT/VCOUNT at 0x04-0x07 aren't part of them)
        if (addr < 0x04000070 && (addr < 0x04000004 || addr >= 0x04000008)) return eng_[0].regs[addr & 0x7F];
        if (addr >= 0x04001000 && addr < 0x04001070) return eng_[1].regs[addr & 0x7F];
        if (uint8_t v; math_read(addr, v)) return v;
        switch (addr) {
        case 0x04000247: return wramcnt_;
        case 0x04000304: case 0x04000305: return byte16(powcnt1_, addr);
        }
        if (addr >= 0x04000240 && addr <= 0x04000249) return vramcnt_[addr <= 0x04000246 ? addr - 0x04000240 : addr - 0x04000241];
    } else {
        switch (addr) {
        case 0x04000136: case 0x04000137: {                  // EXTKEYIN: X, Y, pen, hinge
            uint32_t ext = 0x007F;   // bit 6 = 1: pen not touching; bit 7 = 0: lid open
            if (keys_ & KeyX) ext &= ~1u;
            if (keys_ & KeyY) ext &= ~2u;
            if (touch_down_) ext &= ~0x40u;
            return byte16(ext, addr);
        }
        case 0x040001C0: case 0x040001C1: return byte16(spicnt_, addr);  // SPICNT (never busy)
        case 0x040001C2: return spidata_;
        case 0x040001C3: return 0;
        case 0x04000241: return wramcnt_;                    // WRAMSTAT
        case 0x04000304: case 0x04000305: return byte16(powcnt2_, addr);
        }
    }

    auto it = h.other_io.find(addr);
    if (!quiet_register(c, addr)) unhandled(c, "I/O read", addr);
    return it == h.other_io.end() ? 0 : it->second;
}

void Nds::io_write(int c, uint32_t addr, uint8_t value) {
    CpuHw& h = hw_[size_t(c)];

    if (addr >= 0x040000B0 && addr < 0x040000E0) {           // DMA registers
        const int ch = int((addr - 0x040000B0) / 12);
        Dma& d = h.dma[size_t(ch)];
        switch ((addr - 0x040000B0) % 12 / 4) {
        case 0: set_byte32(d.sad, addr, value); break;
        case 1: set_byte32(d.dad, addr, value); break;
        default: {
            uint32_t old = d.cnt;
            set_byte32(d.cnt, addr, value);
            if ((addr & 3) == 3) dma_control_written(c, ch, old);  // the enable bit lives in the top byte
        }
        }
        return;
    }
    if (addr >= 0x04000100 && addr < 0x04000110) {           // timers
        Timer& t = h.timers[(addr - 0x04000100) / 4];
        if (!(addr & 2)) { set_byte16(t.reload, addr, value); return; }
        if (addr & 1) return;
        bool starting = !(t.control & 0x80) && (value & 0x80);
        t.control = value & 0xC7;
        if (starting) { t.counter = t.reload; t.sub = 0; }
        return;
    }

    switch (addr) {
    case 0x04000004: h.dispstat = uint16_t((h.dispstat & 0xFF00) | (value & 0xB8)); return;
    case 0x04000005: h.dispstat = uint16_t((h.dispstat & 0x00FF) | (value << 8)); return;
    case 0x04000006: case 0x04000007: return;               // VCOUNT: read-only here
    case 0x04000180: return;                                 // IPCSYNC low byte: read-only
    case 0x04000181: {
        h.ipcsync = uint16_t(((value << 8) & 0x4F00));       // output bits + IRQ enable
        if ((value & 0x20) && (hw_[size_t(1 - c)].ipcsync & 0x4000)) raise_irq(1 - c, IrqIpcSync);
        return;
    }
    case 0x04000184: {                                       // IPCFIFOCNT, low byte
        bool enabling = !(h.fifocnt & 0x0004) && (value & 0x04);
        h.fifocnt = uint16_t((h.fifocnt & 0xFF00) | (value & 0x04));
        if (value & 0x08) hw_[size_t(1 - c)].fifo_in.clear();     // clear our send FIFO
        if (enabling && hw_[size_t(1 - c)].fifo_in.empty()) raise_irq(c, IrqIpcSendEmpty);
        return;
    }
    case 0x04000185: {                                       // IPCFIFOCNT, high byte
        bool enabling = !(h.fifocnt & 0x0400) && (value & 0x04);
        h.fifocnt = uint16_t((h.fifocnt & 0x00FF) | ((value & 0x84) << 8));
        if (value & 0x40) h.fifo_error = false;              // write 1 to acknowledge an error
        if (enabling && !h.fifo_in.empty()) raise_irq(c, IrqIpcRecvNotEmpty);
        return;
    }
    case 0x040001A0: case 0x040001A1: set_byte16(auxspicnt_, addr, value); auxspicnt_ &= 0xE043; aux_control_written(); return;
    case 0x040001A2: aux_data_written(value); return;        // AUXSPIDATA: one byte to the save chip
    case 0x040001A3: return;
    case 0x040001A4: case 0x040001A5: case 0x040001A6: case 0x040001A7: {
        uint32_t keep_ready = romctrl_ & 0x00800000u;        // "data ready" is read-only
        set_byte32(romctrl_, addr, value);
        romctrl_ = (romctrl_ & ~0x00800000u) | keep_ready;
        if (addr == 0x040001A7 && (value & 0x80)) cart_start();
        return;
    }
    case 0x04000204: case 0x04000205: if (c == 0) set_byte16(exmemcnt_, addr, value); return;
    case 0x04000208: h.ime = value & 1; update_irq(c); return;
    case 0x04000209: case 0x0400020A: case 0x0400020B: return;
    case 0x04000210: case 0x04000211: case 0x04000212: case 0x04000213:
        set_byte32(h.ie, addr, value); update_irq(c); return;
    case 0x04000214: case 0x04000215: case 0x04000216: case 0x04000217:
        h.iflags &= ~(uint32_t(value) << (8 * (addr & 3)));  // write 1 to acknowledge
        update_irq(c);
        return;
    case 0x04000300: postflg_[c] = value & 1; return;
    }
    if (addr >= 0x040001A8 && addr < 0x040001B0) { cart_cmd_[addr - 0x040001A8] = value; return; }

    if (c == 0) {
        if (addr < 0x04000070 && (addr < 0x04000004 || addr >= 0x04000008)) {
            eng_[0].regs[addr & 0x7F] = value; engine_reg_written(0, addr & 0x7F); return;
        }
        if (addr >= 0x04001000 && addr < 0x04001070) {
            eng_[1].regs[addr & 0x7F] = value; engine_reg_written(1, addr & 0x7F); return;
        }
        if (math_write(addr, value)) return;
        if (addr == 0x04000247) { wramcnt_ = value & 3; return; }
        if (addr >= 0x04000240 && addr <= 0x04000249) {
            vramcnt_[addr <= 0x04000246 ? addr - 0x04000240 : addr - 0x04000241] = value;
            rebuild_vram_map();
            return;
        }
        if (addr == 0x04000304 || addr == 0x04000305) { set_byte16(powcnt1_, addr, value); powcnt1_ &= 0x820F; return; }
    } else {
        if (addr == 0x04000301) {                            // HALTCNT: 0x80 = halt
            if ((value & 0xC0) != 0) arm7.halted = true;
            return;
        }
        if (addr == 0x04000304 || addr == 0x04000305) { set_byte16(powcnt2_, addr, value); powcnt2_ &= 0x0003; return; }
        if (addr == 0x040001C0) { spicnt_ = uint16_t((spicnt_ & 0xFF00) | (value & 0x03)); return; }
        if (addr == 0x040001C1) { spicnt_ = uint16_t((spicnt_ & 0x00FF) | ((value & 0xCF) << 8)); spi_control_written(); return; }
        if (addr == 0x040001C2) { spi_data_written(value); return; }   // SPIDATA: one byte to the chip
        if (addr == 0x040001C3) return;
    }

    h.other_io[addr] = value;
    if (!quiet_register(c, addr)) unhandled(c, "I/O write", addr);
}

}  // namespace ds
