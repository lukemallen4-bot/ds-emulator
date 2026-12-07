// Fuzz harness for tools/fuzz/diff.py (built as "cpu_fuzz_harness").
// Reads test cases from stdin, runs ONE instruction on our ArmCpu, prints the result.
// Input line:  A|T opcode r0 ... r15 cpsr   (hex)
// Output line: r0 ... r15 cpsr               (hex)
#include "cpu/arm_cpu.h"
#include <cstdio>
#include <vector>
using namespace ds;
struct FlatBus : Bus {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x10000);
    uint32_t idx(uint32_t a) const { return a & 0xFFFF; }
    uint8_t read8(uint32_t a) override { return mem[idx(a)]; }
    uint16_t read16(uint32_t a) override { return uint16_t(read8(a) | (read8(a + 1) << 8)); }
    uint32_t read32(uint32_t a) override { return read16(a) | (uint32_t(read16(a + 2)) << 16); }
    void write8(uint32_t a, uint8_t v) override { mem[idx(a)] = v; }
    void write16(uint32_t a, uint16_t v) override { write8(a, uint8_t(v)); write8(a + 1, uint8_t(v >> 8)); }
    void write32(uint32_t a, uint32_t v) override { write16(a, uint16_t(v)); write16(a + 2, uint16_t(v >> 16)); }
};
int main() {
    char kind; unsigned op;
    while (std::scanf(" %c %x", &kind, &op) == 2) {
        unsigned regs[16], cpsr;
        bool ok_in = true;
        for (auto& v : regs) ok_in = ok_in && std::scanf("%x", &v) == 1;
        ok_in = ok_in && std::scanf("%x", &cpsr) == 1;
        if (!ok_in) return 1;
        FlatBus bus; ArmCpu cpu(ArmArch::ARMv5TE); cpu.bus = &bus; cpu.reset(0);
        cpu.set_cpsr(cpsr);
        for (int i = 0; i < 16; i++) cpu.r[i] = regs[i];
        if (kind == 'A') bus.write32(regs[15], op); else bus.write16(regs[15], uint16_t(op));
        bool ok = cpu.step();
        for (int i = 0; i < 16; i++) std::printf("%x ", cpu.r[i]);
        std::printf("%x %d\n", cpu.cpsr(), ok ? 1 : 0);
    }
}
