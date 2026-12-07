// Test machine: an ArmCpu wired to 64 KB of plain RAM, with a program
// loaded at 0x1000 (exception vectors are at 0x00).
#pragma once

#include "cpu/arm_cpu.h"
#include <cstdint>
#include <vector>

namespace ds::test {

// 64 KB of plain RAM, little-endian like the DS.
struct FlatBus : Bus {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x10000);
    uint32_t idx(uint32_t a) const { return a & 0xFFFF; }
    uint8_t  read8(uint32_t a) override { return mem[idx(a)]; }
    uint16_t read16(uint32_t a) override { return uint16_t(read8(a) | (read8(a + 1) << 8)); }
    uint32_t read32(uint32_t a) override { return read16(a) | (uint32_t(read16(a + 2)) << 16); }
    void write8(uint32_t a, uint8_t v) override { mem[idx(a)] = v; }
    void write16(uint32_t a, uint16_t v) override { write8(a, uint8_t(v)); write8(a + 1, uint8_t(v >> 8)); }
    void write32(uint32_t a, uint32_t v) override { write16(a, uint16_t(v)); write16(a + 2, uint16_t(v >> 16)); }
};

using Program = std::vector<uint32_t>;       // ARM code, 32-bit words
using ThumbProgram = std::vector<uint16_t>;  // Thumb (or mixed) code, 16-bit halfwords
constexpr uint32_t BASE = 0x1000;  // programs load here; exception vectors are at 0x00

// A CPU + RAM with a program loaded, ready to run.
struct Machine {
    FlatBus bus;
    ArmCpu cpu;
    uint32_t end;

    explicit Machine(const Program& p, ArmArch arch = ArmArch::ARMv5TE) : cpu(arch) {
        for (size_t i = 0; i < p.size(); i++) bus.write32(BASE + uint32_t(i) * 4, p[i]);
        cpu.bus = &bus;
        cpu.reset(0);
        cpu.r[15] = BASE;
        end = BASE + uint32_t(p.size()) * 4;
    }
    explicit Machine(const ThumbProgram& p, ArmArch arch = ArmArch::ARMv5TE) : cpu(arch) {
        for (size_t i = 0; i < p.size(); i++) bus.write16(BASE + uint32_t(i) * 2, p[i]);
        cpu.bus = &bus;
        cpu.reset(0);
        cpu.set_flag(psr::T, true);  // start in Thumb state
        cpu.r[15] = BASE;
        end = BASE + uint32_t(p.size()) * 2;
    }
    // Run until the PC falls off the end of the program. False = got stuck.
    bool run(int max_steps = 1000) {
        for (int i = 0; i < max_steps && cpu.r[15] != end; i++)
            if (!cpu.step()) return false;
        return cpu.r[15] == end;
    }
    uint32_t mem32(uint32_t a) { return bus.read32(a); }
    bool flags(bool n, bool z, bool c, bool v) const {
        return cpu.n() == n && cpu.z() == z && cpu.c() == c && cpu.v() == v;
    }
};

}  // namespace ds::test
