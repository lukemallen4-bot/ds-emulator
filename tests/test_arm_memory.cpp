// Step 2b tests: loads/stores, multiplies, swap, ARM9 DSP extras, CP15.
// Wherever the ARM7 and ARM9 behave differently, both are tested.
//
// Programs assembled + linked at 0x1000 with llvm-mc / ld.lld. A few edge
// cases that ARM calls "unpredictable" (so LLVM refuses to assemble them)
// are written as raw words - each was checked with LLVM's disassembler.

#include "check.h"
#include "machine.h"

using namespace ds;
using namespace ds::test;

namespace {

constexpr ArmArch ARM7 = ArmArch::ARMv4T;
constexpr ArmArch ARM9 = ArmArch::ARMv5TE;

// ---------------------------------------------------------------------------
const Program ldr_modes = {
    0xE5910000,  // ldr r0, [r1]
    0xE5B12004,  // ldr r2, [r1, #4]!
    0xE4913004,  // ldr r3, [r1], #4
    0xE5114008,  // ldr r4, [r1, #-8]
    0xE7115106,  // ldr r5, [r1, -r6, lsl #2]
};
const Program ldr_misaligned = {
    0xE5910000,  // ldr r0, [r1]
};
const Program store_bytes = {
    0xE5810000,  // str r0, [r1]
    0xE5C10005,  // strb r0, [r1, #5]
    0xE5D12001,  // ldrb r2, [r1, #1]
    0xE5D13005,  // ldrb r3, [r1, #5]
};
const Program ldr_pc = {
    0xE591F000,  // ldr pc, [r1]
};
const Program str_pc = {
    0xE581F000,  // str pc, [r1]
};
const Program ldr_base_wb = {
    0xE4911004,  // ldr r1, [r1], #4
};
const Program ldr_literal = {
    0xE59F0000,  // ldr r0, [pc, #0]
    0xEA000000,  // b skip
    0xDEADBEEF,  // .word 0xDEADBEEF
};
const Program halfwords = {
    0xE1D100B0,  // ldrh r0, [r1]
    0xE1D120F2,  // ldrsh r2, [r1, #2]
    0xE1D130D2,  // ldrsb r3, [r1, #2]
    0xE1D140D1,  // ldrsb r4, [r1, #1]
    0xE1C150B4,  // strh r5, [r1, #4]
    0xE1F160B4,  // ldrh r6, [r1, #4]!
};
const Program ldrh_odd = {
    0xE1D100B0,  // ldrh r0, [r1]
    0xE1D120F0,  // ldrsh r2, [r1]
};
const Program ldrd_strd = {
    0xE1C120F0,  // strd r2, r3, [r1]
    0xE1C140D0,  // ldrd r4, r5, [r1]
};
const Program push_pop = {
    0xE3A0DA03,  // mov sp, #0x3000
    0xE3A00001,  // mov r0, #1
    0xE3A01002,  // mov r1, #2
    0xE3A02003,  // mov r2, #3
    0xE92D0007,  // push {r0-r2}
    0xE3A00000,  // mov r0, #0
    0xE3A01000,  // mov r1, #0
    0xE3A02000,  // mov r2, #0
    0xE8BD0007,  // pop {r0-r2}
};
const Program ldm_stm_modes = {
    0xE8A00006,  // stmia r0!, {r1, r2}
    0xE9300018,  // ldmdb r0!, {r3, r4}
    0xE9800006,  // stmib r0, {r1, r2}
    0xE2800008,  // add r0, r0, #8
    0xE8100060,  // ldmda r0, {r5, r6}
};
const Program pop_pc = {
    0xE49DF004,  // pop {pc}
};
const Program stm_user = {
    0xE8C06000,  // stmia r0, {sp, lr}^
};
const Program ldm_user = {
    0xE8D06000,  // ldmia r0, {sp, lr}^
};
const Program ldm_eret = {
    0xE8FD8001,  // ldmia sp!, {r0, pc}^
};
const Program stm_base_first = {
    0xE8A00003,  // stmia r0!, {r0, r1}
};
const Program stm_base_second = {
    0xE8A10003,  // stmia r1!, {r0, r1}
};
const Program ldm_base_first = {
    0xE8B00003,  // ldmia r0!, {r0, r1}
};
const Program ldm_base_last = {
    0xE8B10003,  // ldmia r1!, {r0, r1}
};
const Program stm_empty = {
    0xE8A00000,  // stmia r0!, {} (empty list)
};
const Program multiply = {
    0xE0000291,  // mul r0, r1, r2
    0xE0230291,  // mla r3, r1, r2, r0
    0xE3A04000,  // mov r4, #0
    0xE0150194,  // muls r5, r4, r1
};
const Program multiply_long = {
    0xE0810392,  // umull r0, r1, r2, r3
    0xE0C54392,  // smull r4, r5, r2, r3
    0xE0A10393,  // umlal r0, r1, r3, r3
    0xE0D76392,  // smulls r6, r7, r2, r3
};
const Program swap = {
    0xE1010092,  // swp r0, r2, [r1]
    0xE1413094,  // swpb r3, r4, [r1]
};
const Program saturating = {
    0xE1020051,  // qadd r0, r1, r2
    0xE1213052,  // qsub r3, r2, r1
    0xE1225054,  // qsub r5, r4, r2
    0xE1416052,  // qdadd r6, r2, r1
};
const Program qadd_plain = {
    0xE1020052,  // qadd r0, r2, r2
};
const Program smul16 = {
    0xE1600281,  // smulbb r0, r1, r2
    0xE16402E1,  // smultt r4, r1, r2
    0xE10532C1,  // smlabt r5, r1, r2, r3
    0xE12602A1,  // smulwb r6, r1, r2
    0xE12732C1,  // smlawt r7, r1, r2, r3
    0xE1498281,  // smlalbb r8, r9, r1, r2
};
const Program smla_overflow = {
    0xE10BA281,  // smlabb r11, r1, r2, r10
};
const Program bkpt = {
    0xE1200070,  // bkpt #0
};
const Program cp15 = {
    0xEE100F10,  // mrc p15, 0, r0, c0, c0, 0
    0xEE011F10,  // mcr p15, 0, r1, c1, c0, 0
    0xEF000000,  // swi #0
};
const Program cp15_halt = {
    0xEE070F90,  // mcr p15, 0, r0, c7, c0, 4
    0xE3A01001,  // mov r1, #1
};

// ---------------------------------------------------------------------------

void test_ldr_str() {
    std::printf("[LDR / STR]\n");
    { Machine m(ldr_modes); m.cpu.r[1] = 0x2000; m.cpu.r[6] = 1;
      m.bus.write32(0x2000, 0x11111111); m.bus.write32(0x2004, 0x22222222);
      m.bus.write32(0x2008, 0x33333333);
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 0x11111111);   // [r1]
      CHECK(m.cpu.r[2] == 0x22222222);   // [r1, #4]!   pre-index + writeback
      CHECK(m.cpu.r[3] == 0x22222222);   // [r1], #4    post-index
      CHECK(m.cpu.r[4] == 0x11111111);   // [r1, #-8]
      CHECK(m.cpu.r[5] == 0x22222222);   // [r1, -r6, lsl #2]
      CHECK(m.cpu.r[1] == 0x2008); }
    for (ArmArch arch : {ARM7, ARM9}) {  // misaligned word load rotates
      Machine m(ldr_misaligned, arch); m.cpu.r[1] = 0x2001;
      m.bus.write32(0x2000, 0x44332211);
      CHECK(m.run()); CHECK(m.cpu.r[0] == 0x11443322); }
    { Machine m(store_bytes); m.cpu.r[0] = 0x12345678; m.cpu.r[1] = 0x2000;
      CHECK(m.run());
      CHECK(m.mem32(0x2000) == 0x12345678); CHECK(m.mem32(0x2004) == 0x00007800);
      CHECK(m.cpu.r[2] == 0x56); CHECK(m.cpu.r[3] == 0x78); }
    { Machine m(ldr_pc, ARM9); m.cpu.r[1] = 0x2000; m.bus.write32(0x2000, 0x3001);
      CHECK(m.cpu.step());               // ARM9: LDR pc can switch to Thumb
      CHECK(m.cpu.thumb()); CHECK(m.cpu.r[15] == 0x3000); }
    { Machine m(ldr_pc, ARM7); m.cpu.r[1] = 0x2000; m.bus.write32(0x2000, 0x3001);
      CHECK(m.cpu.step());               // ARM7: it can't
      CHECK(!m.cpu.thumb()); CHECK(m.cpu.r[15] == 0x3000); }
    { Machine m(str_pc); m.cpu.r[1] = 0x2000;
      CHECK(m.run()); CHECK(m.mem32(0x2000) == BASE + 12); }  // STR pc stores +12
    for (ArmArch arch : {ARM7, ARM9}) {  // load into the base: loaded value wins
      Machine m(ldr_base_wb, arch); m.cpu.r[1] = 0x2000; m.bus.write32(0x2000, 0xCAFE);
      CHECK(m.run()); CHECK(m.cpu.r[1] == 0xCAFE); }
    { Machine m(ldr_literal);            // PC-relative constant, like "ldr r0, =value"
      CHECK(m.run()); CHECK(m.cpu.r[0] == 0xDEADBEEF); }
}

void test_halfwords() {
    std::printf("[LDRH / STRH / LDRSB / LDRSH / LDRD / STRD]\n");
    { Machine m(halfwords); m.cpu.r[1] = 0x2000; m.cpu.r[5] = 0x00ABCDEF;
      m.bus.write32(0x2000, 0x8180F0FF);
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 0x0000F0FF);   // LDRH: zero-extended
      CHECK(m.cpu.r[2] == 0xFFFF8180);   // LDRSH: sign-extended
      CHECK(m.cpu.r[3] == 0xFFFFFF80);   // LDRSB
      CHECK(m.cpu.r[4] == 0xFFFFFFF0);
      CHECK(m.mem32(0x2004) == 0x0000CDEF);  // STRH writes only 16 bits
      CHECK(m.cpu.r[6] == 0xCDEF); CHECK(m.cpu.r[1] == 0x2004); }
    { Machine m(ldrh_odd, ARM9); m.cpu.r[1] = 0x2001; m.bus.write32(0x2000, 0x8211);
      CHECK(m.run());                    // ARM9: odd address just ignores bit 0
      CHECK(m.cpu.r[0] == 0x8211); CHECK(m.cpu.r[2] == 0xFFFF8211); }
    { Machine m(ldrh_odd, ARM7); m.cpu.r[1] = 0x2001; m.bus.write32(0x2000, 0x8211);
      CHECK(m.run());                    // ARM7: LDRH rotates, LDRSH becomes LDRSB
      CHECK(m.cpu.r[0] == 0x11000082); CHECK(m.cpu.r[2] == 0xFFFFFF82); }
    { Machine m(ldrd_strd, ARM9); m.cpu.r[1] = 0x2000; m.cpu.r[2] = 0xAAAA; m.cpu.r[3] = 0xBBBB;
      CHECK(m.run());
      CHECK(m.mem32(0x2000) == 0xAAAA); CHECK(m.mem32(0x2004) == 0xBBBB);
      CHECK(m.cpu.r[4] == 0xAAAA); CHECK(m.cpu.r[5] == 0xBBBB); }
    { Machine m(ldrd_strd, ARM7);        // ARM7 has no LDRD/STRD
      CHECK(m.cpu.step()); CHECK(m.cpu.mode() == Mode::Undefined); }
}

void test_ldm_stm() {
    std::printf("[LDM / STM / PUSH / POP]\n");
    { Machine m(push_pop); CHECK(m.run());
      CHECK(m.cpu.r[0] == 1); CHECK(m.cpu.r[1] == 2); CHECK(m.cpu.r[2] == 3);
      CHECK(m.cpu.r[13] == 0x3000);
      CHECK(m.mem32(0x2FF4) == 1); CHECK(m.mem32(0x2FFC) == 3); }  // lowest reg, lowest address
    { Machine m(ldm_stm_modes); m.cpu.r[0] = 0x2000; m.cpu.r[1] = 0x11; m.cpu.r[2] = 0x22;
      CHECK(m.run());
      CHECK(m.cpu.r[3] == 0x11); CHECK(m.cpu.r[4] == 0x22);    // STMIA then LDMDB
      CHECK(m.mem32(0x2004) == 0x11); CHECK(m.mem32(0x2008) == 0x22);  // STMIB
      CHECK(m.cpu.r[5] == 0x11); CHECK(m.cpu.r[6] == 0x22); }  // LDMDA
    { Machine m(pop_pc, ARM9); m.cpu.r[13] = 0x2000; m.bus.write32(0x2000, 0x3001);
      CHECK(m.cpu.step());               // ARM9: POP {pc} can return into Thumb
      CHECK(m.cpu.thumb()); CHECK(m.cpu.r[15] == 0x3000); CHECK(m.cpu.r[13] == 0x2004); }
    { Machine m(pop_pc, ARM7); m.cpu.r[13] = 0x2000; m.bus.write32(0x2000, 0x3001);
      CHECK(m.cpu.step()); CHECK(!m.cpu.thumb()); CHECK(m.cpu.r[15] == 0x3000); }

    // ^ without PC: transfer the User-mode registers (OS task switching)
    { Machine m(stm_user);
      m.cpu.set_mode(Mode::User); m.cpu.r[13] = 0x111; m.cpu.r[14] = 0x222;
      m.cpu.set_mode(Mode::Irq);  m.cpu.r[13] = 0x999; m.cpu.r[14] = 0x888;
      m.cpu.r[0] = 0x2000;
      CHECK(m.cpu.step());
      CHECK(m.mem32(0x2000) == 0x111); CHECK(m.mem32(0x2004) == 0x222);
      CHECK(m.cpu.mode() == Mode::Irq); CHECK(m.cpu.r[13] == 0x999); }
    { Machine m(ldm_user);
      m.cpu.set_mode(Mode::Irq); m.cpu.r[13] = 0x999; m.cpu.r[0] = 0x2000;
      m.bus.write32(0x2000, 0x555); m.bus.write32(0x2004, 0x666);
      CHECK(m.cpu.step());
      CHECK(m.cpu.r[13] == 0x999);       // IRQ's own SP untouched
      m.cpu.set_mode(Mode::User);
      CHECK(m.cpu.r[13] == 0x555); CHECK(m.cpu.r[14] == 0x666); }
    // ^ with PC: return from exception (restores CPSR from SPSR)
    { Machine m(ldm_eret);
      m.cpu.r[13] = 0x2000; m.cpu.set_spsr(uint32_t(Mode::User) | psr::C);
      m.bus.write32(0x2000, 0x77); m.bus.write32(0x2004, 0x3000);
      CHECK(m.cpu.step());
      CHECK(m.cpu.r[0] == 0x77); CHECK(m.cpu.mode() == Mode::User);
      CHECK(m.cpu.c()); CHECK(m.cpu.r[15] == 0x3000);
      m.cpu.set_mode(Mode::Supervisor); CHECK(m.cpu.r[13] == 0x2008); }

    // Base register inside the list - ARM7 and ARM9 disagree
    for (ArmArch arch : {ARM7, ARM9}) {  // base stored first: old value on both
      Machine m(stm_base_first, arch); m.cpu.r[0] = 0x2000; m.cpu.r[1] = 5;
      CHECK(m.run()); CHECK(m.mem32(0x2000) == 0x2000); CHECK(m.cpu.r[0] == 0x2008); }
    { Machine m(stm_base_second, ARM7); m.cpu.r[0] = 7; m.cpu.r[1] = 0x2000;
      CHECK(m.run()); CHECK(m.mem32(0x2004) == 0x2008); }  // ARM7: new base
    { Machine m(stm_base_second, ARM9); m.cpu.r[0] = 7; m.cpu.r[1] = 0x2000;
      CHECK(m.run()); CHECK(m.mem32(0x2004) == 0x2000); }  // ARM9: old base
    { Machine m(ldm_base_first, ARM7); m.cpu.r[0] = 0x2000;
      m.bus.write32(0x2000, 0xA0); m.bus.write32(0x2004, 0xA1);
      CHECK(m.run()); CHECK(m.cpu.r[0] == 0xA0); }    // ARM7: loaded value
    { Machine m(ldm_base_first, ARM9); m.cpu.r[0] = 0x2000;
      m.bus.write32(0x2000, 0xA0); m.bus.write32(0x2004, 0xA1);
      CHECK(m.run()); CHECK(m.cpu.r[0] == 0x2008); }  // ARM9: written-back base
    for (ArmArch arch : {ARM7, ARM9}) {  // base is the LAST register: loaded value
      Machine m(ldm_base_last, arch); m.cpu.r[1] = 0x2000;
      m.bus.write32(0x2000, 0xA0); m.bus.write32(0x2004, 0xA1);
      CHECK(m.run()); CHECK(m.cpu.r[0] == 0xA0); CHECK(m.cpu.r[1] == 0xA1); }

    // Empty register list
    { Machine m(stm_empty, ARM7); m.cpu.r[0] = 0x2000;
      CHECK(m.run()); CHECK(m.mem32(0x2000) == BASE + 12); CHECK(m.cpu.r[0] == 0x2040); }
    { Machine m(stm_empty, ARM9); m.cpu.r[0] = 0x2000;
      CHECK(m.run()); CHECK(m.mem32(0x2000) == 0); CHECK(m.cpu.r[0] == 0x2040); }
}

void test_multiply_and_swap() {
    std::printf("[multiply + swap]\n");
    { Machine m(multiply); m.cpu.r[1] = 7; m.cpu.r[2] = 6;
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 42); CHECK(m.cpu.r[3] == 84);
      CHECK(m.cpu.r[5] == 0); CHECK(m.cpu.z()); }
    { Machine m(multiply_long); m.cpu.r[2] = 0xFFFFFFFF; m.cpu.r[3] = 2;
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 2); CHECK(m.cpu.r[1] == 2);   // UMULL then UMLAL (+4)
      CHECK(m.cpu.r[4] == 0xFFFFFFFE); CHECK(m.cpu.r[5] == 0xFFFFFFFF);  // SMULL: -1 * 2
      CHECK(m.cpu.n()); CHECK(!m.cpu.z()); }
    { Machine m(swap); m.cpu.r[1] = 0x2000; m.cpu.r[2] = 0x55667788; m.cpu.r[4] = 0x99;
      m.bus.write32(0x2000, 0x11223344);
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 0x11223344);   // SWP: old word out...
      CHECK(m.cpu.r[3] == 0x88);         // SWPB: old byte out...
      CHECK(m.mem32(0x2000) == 0x55667799); }  // ...new values in
}

void test_dsp() {
    std::printf("[ARM9 DSP: saturating + 16-bit multiplies]\n");
    { Machine m(saturating); m.cpu.r[1] = 0x7FFFFFFF; m.cpu.r[2] = 1; m.cpu.r[4] = 0x80000000;
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 0x7FFFFFFF);   // QADD clamps at the top
      CHECK(m.cpu.r[3] == 0x80000002);   // QSUB in range: normal result
      CHECK(m.cpu.r[5] == 0x80000000);   // QSUB clamps at the bottom
      CHECK(m.cpu.r[6] == 0x7FFFFFFF);   // QDADD
      CHECK(m.cpu.cpsr() & psr::Q); }
    { Machine m(qadd_plain); m.cpu.r[2] = 1;
      CHECK(m.run()); CHECK(m.cpu.r[0] == 2); CHECK(!(m.cpu.cpsr() & psr::Q)); }
    { Machine m(qadd_plain, ARM7);       // not on the ARM7
      CHECK(m.cpu.step()); CHECK(m.cpu.mode() == Mode::Undefined); }
    { Machine m(smul16); m.cpu.r[1] = 0xFFFF0003; m.cpu.r[2] = 0x00020004; m.cpu.r[3] = 10;
      m.cpu.r[8] = 0xFFFFFFFF; m.cpu.r[9] = 0;
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 12);           // SMULBB  3 * 4
      CHECK(m.cpu.r[4] == 0xFFFFFFFE);   // SMULTT -1 * 2
      CHECK(m.cpu.r[5] == 16);           // SMLABT  3 * 2 + 10
      CHECK(m.cpu.r[6] == 0xFFFFFFFC);   // SMULWB (0xFFFF0003 * 4) >> 16
      CHECK(m.cpu.r[7] == 8);            // SMLAWT (0xFFFF0003 * 2) >> 16 + 10
      CHECK(m.cpu.r[8] == 0xB); CHECK(m.cpu.r[9] == 1);  // SMLALBB 64-bit accumulate
      CHECK(!(m.cpu.cpsr() & psr::Q)); }
    { Machine m(smla_overflow); m.cpu.r[1] = 0xFFFF0003; m.cpu.r[2] = 0x00020004;
      m.cpu.r[10] = 0x7FFFFFFF;
      CHECK(m.run());
      CHECK(m.cpu.r[11] == 0x8000000B);  // wraps (doesn't clamp)...
      CHECK(m.cpu.cpsr() & psr::Q); }    // ...but flags Q
}

void test_cp15_and_bkpt() {
    std::printf("[CP15 + BKPT]\n");
    { Machine m(bkpt); CHECK(m.cpu.step());
      CHECK(m.cpu.mode() == Mode::Abort); CHECK(m.cpu.r[15] == 0x0C); CHECK(m.cpu.r[14] == BASE + 4); }
    { Machine m(bkpt, ARM7); CHECK(m.cpu.step()); CHECK(m.cpu.mode() == Mode::Undefined); }
    { Machine m(cp15); m.cpu.r[1] = 0x00002078;
      CHECK(m.cpu.step()); CHECK(m.cpu.r[0] == 0x41059461);   // MRC: read the CPU ID
      CHECK(m.cpu.step()); CHECK(m.cpu.cp15.control == 0x00002078);
      CHECK(m.cpu.step()); CHECK(m.cpu.r[15] == 0xFFFF0008); } // bit 13: high vectors
    { Machine m(cp15, ARM7);             // the ARM7 has no CP15
      CHECK(m.cpu.step()); CHECK(m.cpu.mode() == Mode::Undefined); }
    { Machine m(cp15_halt);
      CHECK(m.cpu.step()); CHECK(m.cpu.cp15.halted);
      CHECK(m.cpu.step()); CHECK(m.cpu.r[15] == BASE + 4); CHECK(m.cpu.r[1] == 0); }  // asleep
}

}  // namespace

void run_memory_tests() {
    test_ldr_str();
    test_halfwords();
    test_ldm_stm();
    test_multiply_and_swap();
    test_dsp();
    test_cp15_and_bkpt();
}
