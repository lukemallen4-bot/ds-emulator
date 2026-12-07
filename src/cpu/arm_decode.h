// ARM instruction decoder - Step 1.
//
// Every ARM instruction is 32 bits. Decoding = looking at fixed bit patterns
// to work out WHICH kind of instruction it is (like the CHIP-8 opcode switch,
// but the patterns overlap, so the order of the checks matters).
// Step 2 will hand each kind to the function that actually executes it.
//
// This decodes the ARM9's full ARMv5TE set. The ARM7 (ARMv4T) lacks CLZ, BLX,
// QADD/QSUB, SMLAxy, BKPT, PLD and LDRD/STRD - Step 2 treats those as Undefined
// on the ARM7.
#pragma once

#include <cstdint>

namespace ds {

enum class ArmOp : uint8_t {
    DataProcessing,          // MOV ADD SUB CMP AND ORR ... (the ALU)
    PsrRead,                 // MRS  - copy CPSR/SPSR into a register
    PsrWrite,                // MSR  - write CPSR/SPSR (flags, mode, ...)
    Multiply,                // MUL MLA
    MultiplyLong,            // UMULL UMLAL SMULL SMLAL (64-bit result)
    SignedMultiply16,        // SMLAxy SMULxy SMLAWy ... (ARM9 only)
    Saturating,              // QADD QSUB QDADD QDSUB (ARM9 only)
    Swap,                    // SWP SWPB - atomic read+write
    HalfwordTransfer,        // LDRH STRH LDRSB LDRSH LDRD STRD
    BranchExchange,          // BX   - jump, maybe switch to Thumb
    BranchLinkExchangeReg,   // BLX Rm (ARM9 only)
    CountLeadingZeros,       // CLZ  (ARM9 only)
    Breakpoint,              // BKPT (ARM9 only)
    SingleDataTransfer,      // LDR STR LDRB STRB
    BlockDataTransfer,       // LDM STM (PUSH/POP)
    Branch,                  // B BL
    BranchLinkExchangeImm,   // BLX label (ARM9 only, cond = 1111)
    Preload,                 // PLD - cache hint, does nothing for us (ARM9 only)
    CoprocDataTransfer,      // LDC STC
    CoprocDataOperation,     // CDP
    CoprocRegisterTransfer,  // MRC MCR - talk to the ARM9's CP15 (cache, memory setup)
    SoftwareInterrupt,       // SWI  - call into the BIOS
    Undefined,
};

ArmOp decode_arm(uint32_t opcode);
const char* name(ArmOp op);

}  // namespace ds
