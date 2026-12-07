// Step 2a tests: run small real ARM programs and check registers and flags.
//
// Every program below was assembled and linked at 0x1000 with LLVM's ARM
// tools (llvm-mc + ld.lld) - so the machine code is exactly what a real
// assembler produces, not hand-typed.

#include "cpu/arm_cpu.h"
#include "check.h"
#include <vector>

using namespace ds;

namespace {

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

using Program = std::vector<uint32_t>;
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
    // Run until the PC falls off the end of the program. False = got stuck.
    bool run(int max_steps = 1000) {
        for (int i = 0; i < max_steps && cpu.r[15] != end; i++)
            if (!cpu.step()) return false;
        return cpu.r[15] == end;
    }
    bool flags(bool n, bool z, bool c, bool v) const {
        return cpu.n() == n && cpu.z() == z && cpu.c() == c && cpu.v() == v;
    }
};

// ---------------------------------------------------------------------------
const Program adds_overflow = {
    0xE3E01102,  // mvn r1, #0x80000000
    0xE2910001,  // adds r0, r1, #1
};
const Program subs_equal = {
    0xE3A00005,  // mov r0, #5
    0xE2501005,  // subs r1, r0, #5
};
const Program subs_less = {
    0xE3A00003,  // mov r0, #3
    0xE2501005,  // subs r1, r0, #5
};
const Program add64 = {
    0xE3E00000,  // mvn r0, #0
    0xE3A01001,  // mov r1, #1
    0xE2900001,  // adds r0, r0, #1
    0xE2A11000,  // adc r1, r1, #0
};
const Program sub64 = {
    0xE3A00000,  // mov r0, #0
    0xE3A01001,  // mov r1, #1
    0xE2500001,  // subs r0, r0, #1
    0xE2C11000,  // sbc r1, r1, #0
};
const Program rsb_neg = {
    0xE3A0000A,  // mov r0, #10
    0xE2601000,  // rsb r1, r0, #0
};
const Program lsl_carry = {
    0xE3A01106,  // mov r1, #0x80000001
    0xE1B00081,  // movs r0, r1, lsl #1
};
const Program lsr32 = {
    0xE3A01106,  // mov r1, #0x80000001
    0xE1B00021,  // movs r0, r1, lsr #32
};
const Program asr32 = {
    0xE3A01106,  // mov r1, #0x80000001
    0xE1B00041,  // movs r0, r1, asr #32
};
const Program rrx = {
    0xE3A01003,  // mov r1, #3
    0xE2512000,  // subs r2, r1, #0
    0xE1B00061,  // movs r0, r1, rrx
};
const Program reg_shift_big = {
    0xE3A01001,  // mov r1, #1
    0xE3A02020,  // mov r2, #32
    0xE1B00211,  // movs r0, r1, lsl r2
    0xE3A02021,  // mov r2, #33
    0xE1B03211,  // movs r3, r1, lsl r2
};
const Program ror_reg32 = {
    0xE3A01106,  // mov r1, #0x80000001
    0xE3A02020,  // mov r2, #32
    0xE1B00271,  // movs r0, r1, ror r2
};
const Program imm_rot_carry = {
    0xE3B00102,  // movs r0, #0x80000000
    0xE21010FF,  // ands r1, r0, #0xFF
};
const Program conditional = {
    0xE3A00001,  // mov r0, #1
    0xE3500001,  // cmp r0, #1
    0x03A0100B,  // moveq r1, #11
    0x13A02016,  // movne r2, #22
};
const Program loop_sum = {
    0xE3A0000A,  // mov r0, #10
    0xE3A01000,  // mov r1, #0
    0xE0811000,  // add r1, r1, r0
    0xE2500001,  // subs r0, r0, #1
    0x1AFFFFFC,  // bne loop
};
const Program bl_call = {
    0xEB000001,  // bl func
    0xE3A02002,  // mov r2, #2
    0xEA000001,  // b done
    0xE3A01001,  // mov r1, #1
    0xE12FFF1E,  // bx lr
};
const Program bx_thumb = {
    0xE28F0001,  // add r0, pc, #1
    0xE12FFF10,  // bx r0
};
const Program msr_mode = {
    0xE10F0000,  // mrs r0, cpsr
    0xE3C0001F,  // bic r0, r0, #0x1F
    0xE3800012,  // orr r0, r0, #0x12
    0xE121F000,  // msr cpsr_c, r0
    0xE3A0DC01,  // mov sp, #0x100
};
const Program user_msr = {
    0xE10F0000,  // mrs r0, cpsr
    0xE380001F,  // orr r0, r0, #0x1F
    0xE121F000,  // msr cpsr_c, r0
    0xE328F20F,  // msr cpsr_f, #0xF0000000
};
const Program swi = {
    0xEF000005,  // swi #5
};
const Program movs_pc_lr = {
    0xE1B0F00E,  // movs pc, lr
};
const Program clz = {
    0xE16F0F11,  // clz r0, r1
};
const Program pc_operand = {
    0xE1A0000F,  // mov r0, pc
    0xE08F3211,  // add r3, pc, r1, lsl r2
};
const Program blx_imm = {
    0xFA000000,  // blx target
    0xE1A00000,  // nop
};

// ---------------------------------------------------------------------------

void test_alu_flags() {
    std::printf("[ALU + flags]\n");
    { Machine m(adds_overflow); CHECK(m.run());   // 0x7FFFFFFF + 1: signed overflow
      CHECK(m.cpu.r[0] == 0x80000000); CHECK(m.flags(true, false, false, true)); }
    { Machine m(subs_equal); CHECK(m.run());      // 5 - 5 = 0, no borrow
      CHECK(m.cpu.r[1] == 0); CHECK(m.flags(false, true, true, false)); }
    { Machine m(subs_less); CHECK(m.run());       // 3 - 5: negative, borrow (C=0)
      CHECK(m.cpu.r[1] == 0xFFFFFFFE); CHECK(m.flags(true, false, false, false)); }
    { Machine m(add64); CHECK(m.run());           // 0x1_FFFFFFFF + 1 with ADC
      CHECK(m.cpu.r[0] == 0); CHECK(m.cpu.r[1] == 2); }
    { Machine m(sub64); CHECK(m.run());           // 0x1_00000000 - 1 with SBC
      CHECK(m.cpu.r[0] == 0xFFFFFFFF); CHECK(m.cpu.r[1] == 0); }
    { Machine m(rsb_neg); CHECK(m.run());         // 0 - 10
      CHECK(m.cpu.r[1] == uint32_t(-10)); }
    { Machine m(conditional); CHECK(m.run());     // EQ runs, NE skipped
      CHECK(m.cpu.r[1] == 11); CHECK(m.cpu.r[2] == 0); }
}

void test_shifter() {
    std::printf("[barrel shifter]\n");
    { Machine m(lsl_carry); CHECK(m.run());       // top bit shifted out -> C
      CHECK(m.cpu.r[0] == 2); CHECK(m.cpu.c()); }
    { Machine m(lsr32); CHECK(m.run());           // LSR #32: result 0, C = bit 31
      CHECK(m.cpu.r[0] == 0); CHECK(m.cpu.c()); CHECK(m.cpu.z()); }
    { Machine m(asr32); CHECK(m.run());           // ASR #32: all sign bits
      CHECK(m.cpu.r[0] == 0xFFFFFFFF); CHECK(m.cpu.c()); }
    { Machine m(rrx); CHECK(m.run());             // old C into bit 31, bit 0 into C
      CHECK(m.cpu.r[0] == 0x80000001); CHECK(m.cpu.c()); }
    { Machine m(reg_shift_big); CHECK(m.run());   // LSL by 32 vs 33 from a register
      CHECK(m.cpu.r[0] == 0); CHECK(m.cpu.r[3] == 0); CHECK(!m.cpu.c()); }
    { Machine m(reg_shift_big); m.cpu.step(); m.cpu.step(); m.cpu.step();
      CHECK(m.cpu.r[0] == 0); CHECK(m.cpu.c()); }  // after LSL #32: C = old bit 0
    { Machine m(ror_reg32); CHECK(m.run());       // ROR by 32: unchanged, C = bit 31
      CHECK(m.cpu.r[0] == 0x80000001); CHECK(m.cpu.c()); }
    { Machine m(imm_rot_carry); CHECK(m.run());   // rotated immediate sets C;
      CHECK(m.cpu.r[1] == 0); CHECK(m.cpu.c()); CHECK(m.cpu.z()); }  // unrotated leaves it
    { Machine m(pc_operand); m.cpu.r[1] = 0; m.cpu.r[2] = 0; CHECK(m.run());
      CHECK(m.cpu.r[0] == BASE + 8);              // PC reads as +8...
      CHECK(m.cpu.r[3] == BASE + 4 + 12); }       // ...or +12 with a register shift
}

void test_branches() {
    std::printf("[branches]\n");
    { Machine m(loop_sum); CHECK(m.run());        // 10+9+...+1
      CHECK(m.cpu.r[1] == 55); CHECK(m.cpu.r[0] == 0); }
    { Machine m(bl_call); CHECK(m.run());         // call a function and return
      CHECK(m.cpu.r[1] == 1); CHECK(m.cpu.r[2] == 2); CHECK(m.cpu.r[14] == BASE + 4); }
    { Machine m(bx_thumb);                        // BX to an odd address = Thumb
      CHECK(m.run());
      CHECK(m.cpu.thumb()); CHECK(m.cpu.r[15] == BASE + 8);
      CHECK(!m.cpu.step()); }                     // stops: Thumb isn't emulated yet
    { Machine m(blx_imm);                         // ARM9: BLX label -> Thumb
      CHECK(m.run()); CHECK(m.cpu.thumb());
      CHECK(m.cpu.r[15] == BASE + 8); CHECK(m.cpu.r[14] == BASE + 4); }
    { Machine m(blx_imm, ArmArch::ARMv4T);        // ARM7: cond 1111 = never
      CHECK(m.run()); CHECK(!m.cpu.thumb()); }
}

void test_psr_and_exceptions() {
    std::printf("[status register + exceptions]\n");
    { Machine m(msr_mode); CHECK(m.run());        // switch SVC -> IRQ with MSR
      CHECK(m.cpu.mode() == Mode::Irq); CHECK(m.cpu.r[13] == 0x100);
      m.cpu.set_mode(Mode::Supervisor); CHECK(m.cpu.r[13] == 0); }  // SVC's SP untouched
    { Machine m(user_msr); m.cpu.set_mode(Mode::User); CHECK(m.run());
      CHECK(m.cpu.mode() == Mode::User);          // can't escalate privileges...
      CHECK(m.flags(true, true, true, true)); }   // ...but can set flags
    { Machine m(swi); m.cpu.set_mode(Mode::User); m.cpu.set_flag(psr::Z, true);
      uint32_t before = m.cpu.cpsr();
      CHECK(m.cpu.step());                        // SWI -> BIOS
      CHECK(m.cpu.mode() == Mode::Supervisor); CHECK(m.cpu.r[15] == 0x08);
      CHECK(m.cpu.r[14] == BASE + 4); CHECK(m.cpu.spsr() == before);
      CHECK(m.cpu.cpsr() & psr::I); }
    { Machine m(movs_pc_lr);                      // return from exception
      m.cpu.set_spsr(uint32_t(Mode::User) | psr::Z); m.cpu.r[14] = 0x2000;
      CHECK(m.cpu.step());
      CHECK(m.cpu.mode() == Mode::User); CHECK(m.cpu.z()); CHECK(m.cpu.r[15] == 0x2000); }
    { Machine m(clz); m.cpu.r[1] = 0x00010000; CHECK(m.run());  // ARM9 has CLZ
      CHECK(m.cpu.r[0] == 15); }
    { Machine m(clz, ArmArch::ARMv4T); m.cpu.r[1] = 0x00010000;  // ARM7 doesn't
      CHECK(m.cpu.step());
      CHECK(m.cpu.mode() == Mode::Undefined); CHECK(m.cpu.r[15] == 0x04);
      CHECK(m.cpu.r[14] == BASE + 4); }
}

}  // namespace

void run_exec_tests() {
    test_alu_flags();
    test_shifter();
    test_branches();
    test_psr_and_exceptions();
}
