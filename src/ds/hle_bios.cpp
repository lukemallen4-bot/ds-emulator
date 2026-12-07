// The DS BIOS calls (SWIs), done in C++ - "high-level emulation".
// Games call the BIOS for small jobs: dividing (the ARM has no divide
// instruction), copying memory, unpacking compressed graphics, and
// sleeping until an interrupt. Behaviour follows GBATEK's "BIOS Functions".
// Registers in, registers out: r0-r3 carry the arguments and results.

#include "ds/nds.h"
#include <cstdio>

namespace ds {

namespace {
constexpr uint32_t MAX_UNPACKED = 4 * 1024 * 1024;  // guard against garbage headers
}

bool Nds::hle_swi(int c, uint32_t n) {
    ArmCpu& p = cpu(c);
    auto& r = p.r;

    switch (n) {
    case 0x03:  // WaitByLoop(r0 = count): a busy-wait - "subs r0, #1; bne" in the real BIOS.
        // It has to take time: games use it to give the other CPU a moment
        // to answer (NitroSDK's start-up handshake hangs if it's instant).
        // So we run this SWI again and again, one step each, 2 per count.
        if (!wait_loop_active_[c]) {
            wait_loop_active_[c] = true;
            wait_loop_left_[c] = int32_t(r[0]) > 0 ? 2 * uint64_t(r[0]) : 0;
        }
        if (wait_loop_left_[c] > 0) {
            wait_loop_left_[c]--;
            p.repeat_current_instruction();
            return true;
        }
        wait_loop_active_[c] = false;
        r[0] = 0;
        return true;

    case 0x04:  // IntrWait(r0 = discard old flags?, r1 = which interrupts)
        bios_intr_wait(c, r[0] != 0, r[1]);
        return true;

    case 0x05:  // VBlankIntrWait: the classic "wait for the next frame"
        bios_intr_wait(c, true, 1);
        return true;

    case 0x06:  // Halt: sleep until any enabled interrupt
        p.halted = true;
        return true;

    case 0x07:  // Sleep (ARM7) - treat as Halt
        if (c == 1) { p.halted = true; return true; }
        break;

    case 0x08:  // SoundBias (ARM7) - sound comes in a later step
        if (c == 1) return true;
        break;

    case 0x09: {  // Div: r0 / r1 -> r0 = quotient, r1 = remainder, r3 = |quotient|
        int64_t num = static_cast<int32_t>(r[0]), den = static_cast<int32_t>(r[1]);
        if (den == 0) {  // the real BIOS gives nonsense here; this is a safe nonsense
            r[0] = num < 0 ? 1u : 0xFFFFFFFFu;
            r[1] = static_cast<uint32_t>(num);
            r[3] = 1;
            return true;
        }
        int64_t q = num / den;
        r[0] = static_cast<uint32_t>(q);
        r[1] = static_cast<uint32_t>(num % den);
        r[3] = static_cast<uint32_t>(q < 0 ? -q : q);
        return true;
    }

    case 0x0B: {  // CpuSet(r0 = source, r1 = dest, r2 = count | fill bit 24 | 32-bit bit 26)
        uint32_t count = r[2] & 0x1FFFFF;
        bool fill = r[2] & (1u << 24), words = r[2] & (1u << 26);
        uint32_t src = r[0], dst = r[1];
        if (words) {
            src &= ~3u; dst &= ~3u;
            for (uint32_t i = 0; i < count; i++)
                write<uint32_t>(c, dst + i * 4, read<uint32_t>(c, fill ? src : src + i * 4));
        } else {
            src &= ~1u; dst &= ~1u;
            for (uint32_t i = 0; i < count; i++)
                write<uint16_t>(c, dst + i * 2, read<uint16_t>(c, fill ? src : src + i * 2));
        }
        return true;
    }

    case 0x0C: {  // CpuFastSet: like CpuSet, always 32-bit, count rounded up to 8 words
        uint32_t count = ((r[2] & 0x1FFFFF) + 7) & ~7u;
        bool fill = r[2] & (1u << 24);
        uint32_t src = r[0] & ~3u, dst = r[1] & ~3u;
        for (uint32_t i = 0; i < count; i++)
            write<uint32_t>(c, dst + i * 4, read<uint32_t>(c, fill ? src : src + i * 4));
        return true;
    }

    case 0x0D: {  // Sqrt(r0) -> r0, integer square root
        uint32_t x = r[0], result = 0, bit = 1u << 30;
        while (bit > x) bit >>= 2;
        while (bit) {  // classic digit-by-digit method, no floating point
            if (x >= result + bit) { x -= result + bit; result = (result >> 1) + bit; }
            else result >>= 1;
            bit >>= 2;
        }
        r[0] = result;
        return true;
    }

    case 0x0E: {  // GetCRC16(r0 = start value, r1 = address, r2 = length in bytes)
        uint32_t crc = r[0] & 0xFFFF;
        for (uint32_t i = 0; i < r[2]; i++) {
            crc ^= read<uint8_t>(c, r[1] + i);
            for (int b = 0; b < 8; b++) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : crc >> 1;
        }
        r[0] = crc;
        return true;
    }

    case 0x0F:  // IsDebugger: no, this is a retail DS
        r[0] = 0;
        return true;

    case 0x10: {  // BitUnPack(r0 = src, r1 = dst, r2 = info): widen 1/2/4/8-bit values
        uint32_t info = r[2];
        uint32_t src_len = read<uint16_t>(c, info);
        uint32_t src_bits = read<uint8_t>(c, info + 2), dst_bits = read<uint8_t>(c, info + 3);
        uint32_t offset = read<uint32_t>(c, info + 4);
        bool offset_zeros = offset & 0x80000000u;
        offset &= 0x7FFFFFFFu;
        if (!src_bits || src_bits > 8 || !dst_bits || dst_bits > 32) return true;
        uint32_t dst = r[1], out = 0, out_bits = 0;
        for (uint32_t i = 0; i < src_len; i++) {
            uint32_t byte = read<uint8_t>(c, r[0] + i);
            for (uint32_t bit = 0; bit < 8; bit += src_bits) {
                uint32_t v = (byte >> bit) & ((1u << src_bits) - 1);
                if (v || offset_zeros) v += offset;
                out |= (dst_bits == 32 ? v : (v & ((1u << dst_bits) - 1))) << out_bits;
                out_bits += dst_bits;
                if (out_bits >= 32) { write<uint32_t>(c, dst, out); dst += 4; out = 0; out_bits = 0; }
            }
        }
        return true;
    }

    // Decompression. Each format starts with a 32-bit header: bits 4-7 the
    // type, bits 8-31 the unpacked size. We unpack into a buffer, then write
    // it out: byte by byte ("Wram" versions) or 16 bits at a time ("Vram"
    // versions - VRAM ignores 8-bit writes).
    case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x18: {
        if (n == 0x16 && c == 1) break;   // Diff8 is ARM9-only
        uint32_t src = r[0], dst = r[1];
        uint32_t header = read<uint32_t>(c, src);
        uint32_t size = header >> 8;
        if (size > MAX_UNPACKED) return true;
        std::vector<uint8_t> out;
        out.reserve(size);
        uint32_t at = src + 4;

        if (n == 0x11 || n == 0x12) {        // LZ77: literals + "copy N bytes from D back"
            while (out.size() < size) {
                uint8_t flags = read<uint8_t>(c, at++);
                for (int b = 7; b >= 0 && out.size() < size; b--) {
                    if (flags & (1 << b)) {
                        uint8_t b0 = read<uint8_t>(c, at++), b1 = read<uint8_t>(c, at++);
                        uint32_t length = (b0 >> 4) + 3u;
                        uint32_t back = (((b0 & 0xFu) << 8) | b1) + 1u;
                        for (uint32_t i = 0; i < length && out.size() < size; i++)
                            out.push_back(back <= out.size() ? out[out.size() - back] : 0);
                    } else {
                        out.push_back(read<uint8_t>(c, at++));
                    }
                }
            }
        } else if (n == 0x14 || n == 0x15) { // run-length: "N copies of X" or "N literal bytes"
            while (out.size() < size) {
                uint8_t flag = read<uint8_t>(c, at++);
                if (flag & 0x80) {
                    uint32_t length = (flag & 0x7Fu) + 3u;
                    uint8_t v = read<uint8_t>(c, at++);
                    for (uint32_t i = 0; i < length && out.size() < size; i++) out.push_back(v);
                } else {
                    uint32_t length = (flag & 0x7Fu) + 1u;
                    for (uint32_t i = 0; i < length && out.size() < size; i++) out.push_back(read<uint8_t>(c, at++));
                }
            }
        } else if (n == 0x13) {              // Huffman: walk a bit tree to each 4/8-bit value
            const uint32_t data_bits = header & 0xF;  // 4 or 8
            if (data_bits != 4 && data_bits != 8) return true;
            const uint32_t tree = src + 4;
            const uint32_t root = tree + 1;
            uint32_t stream = tree + (read<uint8_t>(c, tree) + 1u) * 2;
            uint32_t node = root, word_out = 0, filled = 0;
            while (out.size() < size) {
                uint32_t bits = read<uint32_t>(c, stream);
                stream += 4;
                for (int b = 31; b >= 0 && out.size() < size; b--) {
                    uint32_t dir = (bits >> b) & 1;
                    uint8_t v = read<uint8_t>(c, node);
                    uint32_t next = (node & ~1u) + (v & 0x3Fu) * 2 + 2 + dir;
                    bool is_data = dir ? (v & 0x40) : (v & 0x80);
                    if (!is_data) { node = next; continue; }
                    word_out |= uint32_t(read<uint8_t>(c, next)) << filled;
                    filled += data_bits;
                    node = root;
                    if (filled == 32) {   // output comes in 32-bit units
                        for (int i = 0; i < 4; i++) out.push_back(uint8_t(word_out >> (8 * i)));
                        word_out = 0;
                        filled = 0;
                    }
                }
            }
        } else if (n == 0x16) {              // Diff8: each byte = previous + difference
            uint8_t acc = 0;
            for (uint32_t i = 0; i < size; i++) { acc = uint8_t(acc + read<uint8_t>(c, at + i)); out.push_back(acc); }
        } else {                             // Diff16 (0x18): same with halfwords
            uint16_t acc = 0;
            for (uint32_t i = 0; i + 1 < size + 1; i += 2) {
                acc = uint16_t(acc + read<uint16_t>(c, at + i));
                out.push_back(uint8_t(acc)); out.push_back(uint8_t(acc >> 8));
            }
            out.resize(size);
        }

        out.resize(size);
        const bool vram = (n == 0x12 || n == 0x15 || n == 0x18);
        if (vram) {
            for (uint32_t i = 0; i < size; i += 2)
                write<uint16_t>(c, (dst & ~1u) + i, uint16_t(out[i] | ((i + 1 < size ? out[i + 1] : 0) << 8)));
        } else if (n == 0x13) {
            for (uint32_t i = 0; i < size; i += 4)
                write<uint32_t>(c, (dst & ~3u) + i, uint32_t(out[i]) | (out[i + 1] << 8) | (out[i + 2] << 16) | (uint32_t(out[i + 3]) << 24));
        } else {
            for (uint32_t i = 0; i < size; i++) write<uint8_t>(c, dst + i, out[i]);
        }
        return true;
    }

    case 0x1F:  // CustomPost: writes POSTFLG
        postflg_[c] = uint8_t(r[0] & 1);
        return true;
    }

    // Anything else: report once, skip it, carry on.
    uint64_t key = (uint64_t(c) << 40) | (2ull << 36) | n;
    if (logged_.insert(key).second && log_budget_-- > 0)
        std::fprintf(stderr, "[%s] BIOS call SWI 0x%02X isn't emulated yet (skipped)\n", c == 0 ? "ARM9" : "ARM7", n);
    return true;
}

// IntrWait / VBlankIntrWait. The game's own interrupt handler records which
// interrupts happened in a "BIOS flags" word (ARM9: end of DTCM - 8;
// ARM7: 0x0380FFF8). We sleep until one of the wanted ones shows up there.
void Nds::bios_intr_wait(int c, bool discard_old, uint32_t mask) {
    ArmCpu& p = cpu(c);
    const uint32_t flags_addr = (c == 0) ? p.cp15.dtcm_base + 0x3FF8 : 0x0380FFF8;
    uint32_t flags = read<uint32_t>(c, flags_addr);
    // "Discard old" means: ignore interrupts from before this call. Only on
    // the first run - when we come back here after waking up, the flag we're
    // waiting for may be exactly what just arrived.
    if (discard_old && !intr_waiting_[c]) {
        flags &= ~mask;
        write<uint32_t>(c, flags_addr, flags);
    }
    if (flags & mask) {  // it's happened: done
        write<uint32_t>(c, flags_addr, flags & ~mask);
        intr_waiting_[c] = false;
        return;
    }
    intr_waiting_[c] = true;
    // Not yet: make sure interrupts are on, sleep, and run this SWI again
    // once the interrupt handler has been and gone.
    hw_[size_t(c)].ime = 1;
    update_irq(c);
    p.halted = true;
    p.repeat_current_instruction();
}

}  // namespace ds
