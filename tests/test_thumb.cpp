// Step 2c tests: the Thumb instruction set, and switching between ARM and
// Thumb ("interworking").
//
// Programs assembled + linked at 0x1000 with llvm-mc / ld.lld (marked as
// ARMv5TE so the linker uses real BLX); comments are llvm-objdump's own
// disassembly. Mixed programs contain ARM words split into two halfwords.

#include "check.h"
#include "machine.h"
#include "cpu/thumb_decode.h"

using namespace ds;
using namespace ds::test;

namespace {

constexpr ArmArch ARM7 = ArmArch::ARMv4T;
constexpr ArmArch ARM9 = ArmArch::ARMv5TE;

// ---------------------------------------------------------------------------
const ThumbProgram t_shift_imm = {
    0x2101,  // movs r1, #0x1
    0x07C8,  // lsls r0, r1, #0x1f
    0x0FC2,  // lsrs r2, r0, #0x1f
    0x17C3,  // asrs r3, r0, #0x1f
    0x084C,  // lsrs r4, r1, #0x1
};
const ThumbProgram t_addsub = {
    0x2005,  // movs r0, #0x5
    0x1CC1,  // adds r1, r0, #0x3
    0x1F42,  // subs r2, r0, #0x5
    0x1843,  // adds r3, r0, r1
    0x1A44,  // subs r4, r0, r1
};
const ThumbProgram t_imm8 = {
    0x20C8,  // movs r0, #0xc8
    0x28C8,  // cmp r0, #0xc8
    0x3037,  // adds r0, #0x37
    0x38FF,  // subs r0, #0xff
};
const ThumbProgram t_logic = {
    0x0002,  // movs r2, r0
    0x400A,  // ands r2, r1
    0x0003,  // movs r3, r0
    0x404B,  // eors r3, r1
    0x0004,  // movs r4, r0
    0x430C,  // orrs r4, r1
    0x0005,  // movs r5, r0
    0x438D,  // bics r5, r1
    0x43CE,  // mvns r6, r1
    0x424F,  // rsbs r7, r1, #0
};
const ThumbProgram t_mul_shift = {
    0x4348,  // muls r0, r1, r0
    0x2201,  // movs r2, #0x1
    0x2321,  // movs r3, #0x21
    0x409A,  // lsls r2, r3
    0x2403,  // movs r4, #0x3
    0x2501,  // movs r5, #0x1
    0x41EC,  // rors r4, r5
};
const ThumbProgram t_carry = {
    0x2000,  // movs r0, #0x0
    0x43C1,  // mvns r1, r0
    0x3101,  // adds r1, #0x1
    0x2205,  // movs r2, #0x5
    0x4142,  // adcs r2, r0
    0x4182,  // sbcs r2, r0
    0x42D2,  // cmn r2, r2
};
const ThumbProgram t_hireg = {
    0x4680,  // mov r8, r0
    0x4488,  // add r8, r1
    0x4642,  // mov r2, r8
    0x4590,  // cmp r8, r2
    0x467B,  // mov r3, pc
};
const ThumbProgram t_loadstore = {
    0x6808,  // ldr r0, [r1]
    0x684A,  // ldr r2, [r1, #0x4]
    0x784B,  // ldrb r3, [r1, #0x1]
    0x884C,  // ldrh r4, [r1, #0x2]
    0x2504,  // movs r5, #0x4
    0x594E,  // ldr r6, [r1, r5]
    0x574F,  // ldrsb r7, [r1, r5]
    0x7208,  // strb r0, [r1, #0x8]
    0x8148,  // strh r0, [r1, #0xa]
    0x60C8,  // str r0, [r1, #0xc]
    0x5F4D,  // ldrsh r5, [r1, r5]
};
const ThumbProgram t_literal_sp = {
    0x4803,  // ldr r0, [pc, #0xc]
    0xA902,  // add r1, sp, #0x8
    0xA201,  // .short 0xa201
    0xB084,  // sub sp, #0x10
    0xB001,  // add sp, #0x4
    0x9001,  // str r0, [sp, #0x4]
    0x9B01,  // ldr r3, [sp, #0x4]
    0xE001,  // b 0x1014 <done>
    0xBABE,  // .word 0xcafebabe
    0xCAFE,
};
const ThumbProgram t_push_pop = {
    0x2001,  // movs r0, #0x1
    0x2102,  // movs r1, #0x2
    0xB503,  // push {r0, r1, lr}
    0x2000,  // movs r0, #0x0
    0x2100,  // movs r1, #0x0
    0xBC03,  // pop {r0, r1}
    0xB001,  // add sp, #0x4
};
const ThumbProgram t_pop_pc = {
    0xBD00,  // pop {pc}
};
const ThumbProgram t_ldm_stm = {
    0xC006,  // stm r0!, {r1, r2}
    0x3808,  // subs r0, #0x8
    0xC818,  // ldm r0!, {r3, r4}
    0x3808,  // subs r0, #0x8
    0xC821,  // ldm r0, {r0, r5}
};
const ThumbProgram t_loop = {
    0x200A,  // movs r0, #0xa
    0x2100,  // movs r1, #0x0
    0x1809,  // adds r1, r1, r0
    0x3801,  // subs r0, #0x1
    0xD1FC,  // bne 0x1004 <loop>
};
const ThumbProgram t_bl = {
    0xF000,  // bl 0x1008 <func>
    0xF802,
    0x2202,  // movs r2, #0x2
    0xE001,  // b 0x100c <done>
    0x2101,  // movs r1, #0x1
    0x4770,  // bx lr
};
const ThumbProgram t_to_arm_and_back = {
    0x4778,  // bx pc
    0x46C0,  // mov r8, r8
    0x1007,  // mov r1, #7
    0xE3A0,
    0x2001,  // add r2, pc, #1
    0xE28F,
    0xFF12,  // bx r2
    0xE12F,
    0x2309,  // movs r3, #0x9
};
const ThumbProgram t_blx_arm = {
    0xF000,  // blx 0x1008 <arm_func>
    0xE802,
    0x2202,  // movs r2, #0x2
    0xE003,  // b 0x1010 <done>
    0x1001,  // mov r1, #1
    0xE3A0,
    0xFF1E,  // bx lr
    0xE12F,
};
const ThumbProgram t_swi_return = {
    0xDF01,  // svc #0x1
    0x2005,  // movs r0, #0x5
};
const ThumbProgram t_undefined = {
    0xDE00,  // <unknown>
};
const ThumbProgram t_bkpt = {
    0xBE00,  // bkpt #0x0
};

// ---------------------------------------------------------------------------

void test_thumb_decoder() {
    std::printf("[Thumb decoder]\n");
    struct Case { uint16_t op; ThumbOp want; const char* text; };
    const Case cases[] = {
        {0x07C8, ThumbOp::MoveShifted,        "lsls r0, r1, #31"},
        {0x1CC1, ThumbOp::AddSubtract,        "adds r1, r0, #3"},
        {0x28C8, ThumbOp::Immediate,          "cmp r0, #200"},
        {0x400A, ThumbOp::Alu,                "ands r2, r1"},
        {0x4680, ThumbOp::HiRegisterBx,       "mov r8, r0"},
        {0x4770, ThumbOp::HiRegisterBx,       "bx lr"},
        {0x4803, ThumbOp::PcRelativeLoad,     "ldr r0, [pc, #12]"},
        {0x594E, ThumbOp::LoadStoreRegister,  "ldr r6, [r1, r5]"},
        {0x574F, ThumbOp::LoadStoreSigned,    "ldrsb r7, [r1, r5]"},
        {0x6808, ThumbOp::LoadStoreImmediate, "ldr r0, [r1]"},
        {0x7208, ThumbOp::LoadStoreImmediate, "strb r0, [r1, #8]"},
        {0x884C, ThumbOp::LoadStoreHalfword,  "ldrh r4, [r1, #2]"},
        {0x9001, ThumbOp::SpRelative,         "str r0, [sp, #4]"},
        {0xA902, ThumbOp::LoadAddress,        "add r1, sp, #8"},
        {0xB084, ThumbOp::AdjustSp,           "sub sp, #16"},
        {0xB503, ThumbOp::PushPop,            "push {r0, r1, lr}"},
        {0xBD00, ThumbOp::PushPop,            "pop {pc}"},
        {0xC006, ThumbOp::MultipleLoadStore,  "stmia r0!, {r1, r2}"},
        {0xD1FC, ThumbOp::ConditionalBranch,  "bne loop"},
        {0xDF01, ThumbOp::SoftwareInterrupt,  "svc #1"},
        {0xDE00, ThumbOp::Undefined,          "(undefined: b<always>)"},
        {0xE001, ThumbOp::Branch,             "b +2"},
        {0xF000, ThumbOp::LongBranchPrefix,   "bl (first half)"},
        {0xF802, ThumbOp::LongBranchSuffix,   "bl (second half)"},
        {0xE802, ThumbOp::LongBranchExchange, "blx (second half)"},
        {0xBE00, ThumbOp::Breakpoint,         "bkpt #0"},
        {0xB200, ThumbOp::Undefined,          "(undefined: newer CPUs' sxth)"},
    };
    for (const Case& t : cases) {
        ThumbOp got = decode_thumb(t.op);
        bool ok = (got == t.want);
        std::printf("  %04X  %-30s -> %-28s %s\n", t.op, t.text, name(got), ok ? "ok" : "WRONG");
        CHECK(ok);
    }
}

void test_thumb_alu() {
    std::printf("[Thumb ALU]\n");
    { Machine m(t_shift_imm); CHECK(m.run());
      CHECK(m.cpu.r[0] == 0x80000000); CHECK(m.cpu.r[2] == 1);
      CHECK(m.cpu.r[3] == 0xFFFFFFFF); CHECK(m.cpu.r[4] == 0);
      CHECK(m.cpu.c()); CHECK(m.cpu.z()); }       // LSR #1 of 1: carry out, zero
    { Machine m(t_addsub); CHECK(m.run());
      CHECK(m.cpu.r[1] == 8); CHECK(m.cpu.r[2] == 0); CHECK(m.cpu.r[3] == 13);
      CHECK(m.cpu.r[4] == 0xFFFFFFFD); CHECK(m.flags(true, false, false, false)); }
    { Machine m(t_imm8); CHECK(m.run());
      CHECK(m.cpu.r[0] == 0); CHECK(m.flags(false, true, true, false)); }
    { Machine m(t_logic); m.cpu.r[0] = 0xF0; m.cpu.r[1] = 0x3C; CHECK(m.run());
      CHECK(m.cpu.r[2] == 0x30); CHECK(m.cpu.r[3] == 0xCC);   // AND, EOR
      CHECK(m.cpu.r[4] == 0xFC); CHECK(m.cpu.r[5] == 0xC0);   // ORR, BIC
      CHECK(m.cpu.r[6] == 0xFFFFFFC3);                        // MVN
      CHECK(m.cpu.r[7] == 0xFFFFFFC4); CHECK(m.cpu.n()); CHECK(!m.cpu.c()); }  // NEG
    { Machine m(t_mul_shift); m.cpu.r[0] = 3; m.cpu.r[1] = 4; CHECK(m.run());
      CHECK(m.cpu.r[0] == 12);                    // MUL
      CHECK(m.cpu.r[2] == 0);                     // LSL by 33 (from a register)
      CHECK(m.cpu.r[4] == 0x80000001); CHECK(m.cpu.c()); CHECK(m.cpu.n()); }  // ROR
    { Machine m(t_carry); CHECK(m.run());         // ADC / SBC chain, then CMN
      CHECK(m.cpu.r[1] == 0); CHECK(m.cpu.r[2] == 5);
      CHECK(m.flags(false, false, false, false)); }
    { Machine m(t_hireg); m.cpu.r[0] = 10; m.cpu.r[1] = 20; CHECK(m.run());
      CHECK(m.cpu.r[8] == 30); CHECK(m.cpu.r[2] == 30); CHECK(m.cpu.z());
      CHECK(m.cpu.r[3] == BASE + 12); }           // PC reads as +4 in Thumb
}

void test_thumb_memory() {
    std::printf("[Thumb loads/stores]\n");
    { Machine m(t_loadstore); m.cpu.r[1] = 0x2000;
      m.bus.write32(0x2000, 0x11223344); m.bus.write32(0x2004, 0x55667788);
      CHECK(m.run());
      CHECK(m.cpu.r[0] == 0x11223344); CHECK(m.cpu.r[2] == 0x55667788);
      CHECK(m.cpu.r[3] == 0x33); CHECK(m.cpu.r[4] == 0x1122);
      CHECK(m.cpu.r[6] == 0x55667788); CHECK(m.cpu.r[7] == 0xFFFFFF88);
      CHECK(m.cpu.r[5] == 0x7788);
      CHECK(m.mem32(0x2008) == 0x33440044); CHECK(m.mem32(0x200C) == 0x11223344); }
    { Machine m(t_literal_sp); m.cpu.r[13] = 0x3000; CHECK(m.run());
      CHECK(m.cpu.r[0] == 0xCAFEBABE);            // constant from the literal pool
      CHECK(m.cpu.r[1] == 0x3008); CHECK(m.cpu.r[2] == 0x100C);
      CHECK(m.cpu.r[13] == 0x2FF4);
      CHECK(m.mem32(0x2FF8) == 0xCAFEBABE); CHECK(m.cpu.r[3] == 0xCAFEBABE); }
    { Machine m(t_push_pop); m.cpu.r[13] = 0x3000; m.cpu.r[14] = 0x1234; CHECK(m.run());
      CHECK(m.cpu.r[0] == 1); CHECK(m.cpu.r[1] == 2); CHECK(m.cpu.r[13] == 0x3000);
      CHECK(m.mem32(0x2FF4) == 1); CHECK(m.mem32(0x2FF8) == 2); CHECK(m.mem32(0x2FFC) == 0x1234); }
    { Machine m(t_ldm_stm); m.cpu.r[0] = 0x2000; m.cpu.r[1] = 0x11; m.cpu.r[2] = 0x22;
      CHECK(m.run());
      CHECK(m.cpu.r[3] == 0x11); CHECK(m.cpu.r[4] == 0x22);
      CHECK(m.cpu.r[0] == 0x11); CHECK(m.cpu.r[5] == 0x22); }  // base in list: loaded value wins
}

void test_thumb_branches() {
    std::printf("[Thumb branches + interworking]\n");
    { Machine m(t_loop); CHECK(m.run()); CHECK(m.cpu.r[1] == 55); }
    { Machine m(t_bl); CHECK(m.run());            // BL (two halves) + BX LR
      CHECK(m.cpu.r[1] == 1); CHECK(m.cpu.r[2] == 2);
      CHECK(m.cpu.r[14] == ((BASE + 4) | 1)); CHECK(m.cpu.thumb()); }
    { Machine m(t_to_arm_and_back); CHECK(m.run());  // Thumb -> ARM -> Thumb
      CHECK(m.cpu.r[1] == 7); CHECK(m.cpu.r[3] == 9); CHECK(m.cpu.thumb()); }
    { Machine m(t_blx_arm, ARM9); CHECK(m.run());    // BLX: call an ARM function
      CHECK(m.cpu.r[1] == 1); CHECK(m.cpu.r[2] == 2); CHECK(m.cpu.thumb()); }
    { Machine m(t_blx_arm, ARM7);                     // ARM7 has no BLX
      CHECK(m.cpu.step()); CHECK(m.cpu.step()); CHECK(m.cpu.mode() == Mode::Undefined); }
    for (uint32_t popped : {0x3000u, 0x3001u}) {      // ARM9 POP {pc}: bit 0 picks the mode
      Machine m(t_pop_pc, ARM9); m.cpu.r[13] = 0x2000; m.bus.write32(0x2000, popped);
      CHECK(m.cpu.step());
      CHECK(m.cpu.thumb() == (popped & 1)); CHECK(m.cpu.r[15] == 0x3000);
      CHECK(m.cpu.r[13] == 0x2004); }
    { Machine m(t_pop_pc, ARM7); m.cpu.r[13] = 0x2000; m.bus.write32(0x2000, 0x3000);
      CHECK(m.cpu.step()); CHECK(m.cpu.thumb()); CHECK(m.cpu.r[15] == 0x3000); }  // ARM7 stays Thumb
}

void test_thumb_exceptions() {
    std::printf("[Thumb exceptions]\n");
    { Machine m(t_swi_return);
      m.bus.write32(0x08, 0xE1B0F00E);           // SWI handler (ARM): movs pc, lr
      CHECK(m.cpu.step());                        // SWI -> ARM handler
      CHECK(!m.cpu.thumb()); CHECK(m.cpu.r[15] == 0x08);
      CHECK(m.cpu.r[14] == BASE + 2); CHECK(m.cpu.spsr() & psr::T);
      CHECK(m.run());                             // handler returns into Thumb
      CHECK(m.cpu.thumb()); CHECK(m.cpu.r[0] == 5); }
    { Machine m(t_undefined); CHECK(m.cpu.step());
      CHECK(m.cpu.mode() == Mode::Undefined); CHECK(m.cpu.r[15] == 0x04);
      CHECK(m.cpu.r[14] == BASE + 2); CHECK(!m.cpu.thumb()); }
    { Machine m(t_bkpt, ARM9); CHECK(m.cpu.step()); CHECK(m.cpu.mode() == Mode::Abort); }
    { Machine m(t_bkpt, ARM7); CHECK(m.cpu.step()); CHECK(m.cpu.mode() == Mode::Undefined); }
}

// Interrupts, tested at the CPU level: interrupt a Thumb loop, return from
// the handler, and the loop must still give the right answer.
void test_interrupts() {
    std::printf("[interrupts]\n");
    Machine m(t_loop);                              // sums 10+9+...+1 into r1
    m.bus.write32(0x18, 0xE25EF004);                // IRQ handler: subs pc, lr, #4
    m.cpu.set_flag(psr::I, false);                  // allow IRQs
    CHECK(m.cpu.step()); CHECK(m.cpu.step()); CHECK(m.cpu.step());
    uint32_t next = m.cpu.r[15];                    // where the loop would continue
    m.cpu.irq_line = true;
    CHECK(m.cpu.step());                            // IRQ taken between instructions
    CHECK(m.cpu.mode() == Mode::Irq); CHECK(!m.cpu.thumb()); CHECK(m.cpu.r[15] == 0x18);
    CHECK(m.cpu.r[14] == next + 4);                 // "next + 4", undone by subs pc, lr, #4
    CHECK(m.cpu.spsr() & psr::T); CHECK(m.cpu.cpsr() & psr::I);
    CHECK(m.cpu.step());                            // IRQ still "on", but I is now set: no re-entry
    m.cpu.irq_line = false;
    CHECK(m.cpu.thumb()); CHECK(m.cpu.r[15] == next); CHECK(m.cpu.mode() == Mode::Supervisor);
    CHECK(m.run()); CHECK(m.cpu.r[1] == 55);

    Machine h(t_loop);                              // halted: sleeps until wake_line
    h.cpu.halted = true;
    for (int i = 0; i < 5; i++) CHECK(h.cpu.step());
    CHECK(h.cpu.r[15] == BASE);                     // didn't move
    h.cpu.wake_line = true;                         // (IRQs masked: it just carries on)
    CHECK(h.cpu.step()); CHECK(!h.cpu.halted); CHECK(h.cpu.r[15] == BASE + 2);
}

}  // namespace

void run_thumb_tests() {
    test_thumb_decoder();
    test_thumb_alu();
    test_thumb_memory();
    test_thumb_branches();
    test_thumb_exceptions();
    test_interrupts();
}
