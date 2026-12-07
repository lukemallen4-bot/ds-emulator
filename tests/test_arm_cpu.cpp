// Step 1 tests: register banking, condition codes, and the ARM decoder.
// Run: .\build\arm_tests.exe   (or: ctest --test-dir build)
//
// The instruction words below were assembled by hand from the ARM
// Architecture Reference Manual - each one is a real instruction.

#include "cpu/arm_cpu.h"
#include "cpu/arm_decode.h"
#include <cstdio>

using namespace ds;

static int checks = 0, failures = 0;
#define CHECK(expr) do { checks++; if (!(expr)) { failures++; \
    std::printf("  FAIL line %d: %s\n", __LINE__, #expr); } } while (0)

static void test_reset() {
    std::printf("[reset]\n");
    ArmCpu cpu;
    cpu.reset(0xFFFF0000);  // ARM9's reset vector
    CHECK(cpu.mode() == Mode::Supervisor);
    CHECK(cpu.r[15] == 0xFFFF0000);
    CHECK(cpu.cpsr() & psr::I);   // interrupts start disabled
    CHECK(cpu.cpsr() & psr::F);
    CHECK(!cpu.thumb());          // starts in ARM state
}

static void test_banking() {
    std::printf("[register banking]\n");
    ArmCpu cpu;
    cpu.reset(0);

    // Supervisor gets its own stack pointer.
    cpu.r[13] = 0x03007FE0;
    cpu.r[0] = 0x1234;            // r0-r7 are shared by every mode

    cpu.set_mode(Mode::Irq);
    CHECK(cpu.r[13] == 0);        // IRQ's SP is separate
    CHECK(cpu.r[0] == 0x1234);
    cpu.r[13] = 0x03007FA0;

    cpu.set_mode(Mode::System);
    cpu.r[13] = 0x03007F00;       // System == User's registers
    cpu.r[8] = 0x88;

    cpu.set_mode(Mode::Fiq);
    CHECK(cpu.r[8] == 0);         // FIQ has its own r8-r12
    cpu.r[8] = 0xF8;

    cpu.set_mode(Mode::User);
    CHECK(cpu.r[13] == 0x03007F00);  // User sees what System wrote
    CHECK(cpu.r[8] == 0x88);

    cpu.set_mode(Mode::Fiq);
    CHECK(cpu.r[8] == 0xF8);      // FIQ's r8 survived

    cpu.set_mode(Mode::Irq);
    CHECK(cpu.r[13] == 0x03007FA0);
    cpu.set_mode(Mode::Supervisor);
    CHECK(cpu.r[13] == 0x03007FE0);

    // SPSR: each exception mode has one; User/System don't.
    cpu.set_spsr(0xABCD001F);
    CHECK(cpu.spsr() == 0xABCD001F);
    cpu.set_mode(Mode::Irq);
    CHECK(cpu.spsr() == 0);
    cpu.set_mode(Mode::User);
    CHECK(cpu.spsr() == cpu.cpsr());
}

static void test_conditions() {
    std::printf("[condition codes]\n");
    ArmCpu cpu;
    cpu.reset(0);
    auto flags = [&](bool n, bool z, bool c, bool v) {
        cpu.set_flag(psr::N, n); cpu.set_flag(psr::Z, z);
        cpu.set_flag(psr::C, c); cpu.set_flag(psr::V, v);
    };
    auto pass = [&](Cond cc) { return cpu.condition_passed(static_cast<uint32_t>(cc)); };

    flags(false, true, true, false);   // like after CMP 5, 5
    CHECK(pass(Cond::EQ));  CHECK(!pass(Cond::NE));
    CHECK(pass(Cond::CS));  CHECK(!pass(Cond::HI));  CHECK(pass(Cond::LS));
    CHECK(pass(Cond::GE));  CHECK(!pass(Cond::GT));  CHECK(pass(Cond::LE));

    flags(false, false, true, false);  // like after CMP 7, 5
    CHECK(pass(Cond::NE));  CHECK(pass(Cond::HI));   CHECK(pass(Cond::GT));
    CHECK(!pass(Cond::LT)); CHECK(pass(Cond::PL));

    flags(true, false, false, false);  // like after CMP 3, 5
    CHECK(pass(Cond::MI));  CHECK(pass(Cond::CC));   CHECK(pass(Cond::LT));
    CHECK(!pass(Cond::GE)); CHECK(pass(Cond::LS));

    flags(true, false, false, true);   // signed overflow: N==V means >=
    CHECK(pass(Cond::VS));  CHECK(pass(Cond::GE));   CHECK(!pass(Cond::VC));

    CHECK(pass(Cond::AL));  CHECK(!pass(Cond::NV));

    // set_nz helper
    cpu.set_nz(0);           CHECK(cpu.z() && !cpu.n());
    cpu.set_nz(0x80000000);  CHECK(!cpu.z() && cpu.n());
}

static void test_decoder() {
    std::printf("[decoder]\n");
    struct Case { uint32_t op; ArmOp want; const char* text; };
    const Case cases[] = {
        {0xE3A00001, ArmOp::DataProcessing,        "mov r0, #1"},
        {0xE0821003, ArmOp::DataProcessing,        "add r1, r2, r3"},
        {0xE1100001, ArmOp::DataProcessing,        "tst r0, r1"},
        {0xE10F0000, ArmOp::PsrRead,               "mrs r0, cpsr"},
        {0xE121F000, ArmOp::PsrWrite,              "msr cpsr_c, r0"},
        {0xE328F20F, ArmOp::PsrWrite,              "msr cpsr_f, #0xF0000000"},
        {0xE0000291, ArmOp::Multiply,              "mul r0, r1, r2"},
        {0xE0810392, ArmOp::MultiplyLong,          "umull r0, r1, r2, r3"},
        {0xE1003281, ArmOp::SignedMultiply16,      "smlabb r0, r1, r2, r3"},
        {0xE1020051, ArmOp::Saturating,            "qadd r0, r1, r2"},
        {0xE1020091, ArmOp::Swap,                  "swp r0, r1, [r2]"},
        {0xE1D100B0, ArmOp::HalfwordTransfer,      "ldrh r0, [r1]"},
        {0xE10100B2, ArmOp::HalfwordTransfer,      "strh r0, [r1, -r2]"},
        {0xE1D100D0, ArmOp::HalfwordTransfer,      "ldrsb r0, [r1]"},
        {0xE1C100D0, ArmOp::HalfwordTransfer,      "ldrd r0, [r1]"},
        {0xE12FFF1E, ArmOp::BranchExchange,        "bx lr"},
        {0xE12FFF33, ArmOp::BranchLinkExchangeReg, "blx r3"},
        {0xE16F0F11, ArmOp::CountLeadingZeros,     "clz r0, r1"},
        {0xE1200070, ArmOp::Breakpoint,            "bkpt #0"},
        {0xE5910004, ArmOp::SingleDataTransfer,    "ldr r0, [r1, #4]"},
        {0xE6810002, ArmOp::SingleDataTransfer,    "str r0, [r1], r2"},
        {0xE8B0000E, ArmOp::BlockDataTransfer,     "ldmia r0!, {r1-r3}"},
        {0xEA000000, ArmOp::Branch,                "b +8"},
        {0x0B000000, ArmOp::Branch,                "bleq +8"},
        {0xFA000000, ArmOp::BranchLinkExchangeImm, "blx +8"},
        {0xF5D1F000, ArmOp::Preload,               "pld [r1]"},
        {0xED900000, ArmOp::CoprocDataTransfer,    "ldc p0, c0, [r0]"},
        {0xEE000000, ArmOp::CoprocDataOperation,   "cdp p0, 0, c0, c0, c0"},
        {0xEE110F10, ArmOp::CoprocRegisterTransfer,"mrc p15, 0, r0, c1, c0, 0"},
        {0xEF000000, ArmOp::SoftwareInterrupt,     "swi #0"},
        {0xE6000010, ArmOp::Undefined,             "(undefined)"},
        {0xE1000000, ArmOp::Undefined,             "(undefined: tst without S)"},
    };
    for (const Case& t : cases) {
        ArmOp got = decode_arm(t.op);
        bool ok = (got == t.want);
        std::printf("  %08X  %-28s -> %-30s %s\n", t.op, t.text, name(got), ok ? "ok" : "WRONG");
        CHECK(ok);
    }
}

int main() {
    test_reset();
    test_banking();
    test_conditions();
    test_decoder();
    if (failures == 0) std::printf("\nAll %d checks passed.\n", checks);
    else std::printf("\n%d of %d checks FAILED.\n", failures, checks);
    return failures == 0 ? 0 : 1;
}
