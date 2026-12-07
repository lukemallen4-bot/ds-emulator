// Thumb instruction decoder - Step 2c.
//
// Thumb is a second instruction set the same CPU can switch into (T flag).
// Each instruction is 16 bits instead of 32: half the memory, and the
// cartridge bus delivers 16 bits at a time, so most DS game code is Thumb.
// The price: only r0-r7 are easy to reach, and only branches are
// conditional. Inside, each Thumb instruction does the same job as some ARM
// instruction, so it reuses the same ALU and memory code.
//
// The ARM7TDMI manual groups Thumb into 19 "formats"; the numbers below
// follow it, so you can look any of them up.
#pragma once

#include <cstdint>

namespace ds {

enum class ThumbOp : uint8_t {
    MoveShifted,          //  1  LSL/LSR/ASR Rd, Rs, #n
    AddSubtract,          //  2  ADD/SUB Rd, Rs, Rn or #3-bit
    Immediate,            //  3  MOV/CMP/ADD/SUB Rd, #8-bit
    Alu,                  //  4  AND EOR LSL LSR ASR ADC SBC ROR TST NEG CMP CMN ORR MUL BIC MVN
    HiRegisterBx,         //  5  ADD/CMP/MOV with r8-r15, BX, BLX Rm (ARM9)
    PcRelativeLoad,       //  6  LDR Rd, [PC, #n]  (constants)
    LoadStoreRegister,    //  7  LDR/STR/LDRB/STRB Rd, [Rb, Ro]
    LoadStoreSigned,      //  8  STRH/LDRH/LDRSB/LDRSH Rd, [Rb, Ro]
    LoadStoreImmediate,   //  9  LDR/STR/LDRB/STRB Rd, [Rb, #n]
    LoadStoreHalfword,    // 10  LDRH/STRH Rd, [Rb, #n]
    SpRelative,           // 11  LDR/STR Rd, [SP, #n]  (local variables)
    LoadAddress,          // 12  ADD Rd, PC/SP, #n
    AdjustSp,             // 13  ADD/SUB SP, #n
    PushPop,              // 14  PUSH {.., LR} / POP {.., PC}
    MultipleLoadStore,    // 15  LDMIA/STMIA Rb!, {...}
    ConditionalBranch,    // 16  Bcond
    SoftwareInterrupt,    // 17  SWI
    Branch,               // 18  B
    LongBranchPrefix,     // 19  BL, first half (high bits of the offset)
    LongBranchSuffix,     // 19  BL, second half
    LongBranchExchange,   // 19  BLX, second half (ARM9 only)
    Breakpoint,           //     BKPT (ARM9 only)
    Undefined,
};

ThumbOp decode_thumb(uint16_t opcode);
const char* name(ThumbOp op);

}  // namespace ds
