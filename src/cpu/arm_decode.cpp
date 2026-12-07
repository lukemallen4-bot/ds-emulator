#include "cpu/arm_decode.h"

namespace ds {

// Each check is "(opcode & mask) == pattern": the mask picks the bits that
// identify the instruction, the pattern says what they must be. Bits not in
// the mask are operands (registers, offsets) and don't matter for decoding.
ArmOp decode_arm(uint32_t op) {
    // Condition 1111 ("never") is reused by the ARM9 for unconditional extras.
    if ((op >> 28) == 0xF) {
        if ((op & 0x0E000000) == 0x0A000000) return ArmOp::BranchLinkExchangeImm;
        if ((op & 0x0D70F000) == 0x0550F000) return ArmOp::Preload;
        return ArmOp::Undefined;
    }

    switch ((op >> 25) & 7) {  // bits 27-25: the broad instruction group
    case 0b000:
        // Special encodings hidden inside the data-processing space. Check
        // these first, or they'd be mistaken for ALU instructions.
        if ((op & 0x0FFFFFF0) == 0x012FFF10) return ArmOp::BranchExchange;
        if ((op & 0x0FFFFFF0) == 0x012FFF30) return ArmOp::BranchLinkExchangeReg;
        if ((op & 0x0FFF0FF0) == 0x016F0F10) return ArmOp::CountLeadingZeros;
        if ((op & 0x0FF000F0) == 0x01200070) return ArmOp::Breakpoint;
        if ((op & 0x0F9000F0) == 0x01000050) return ArmOp::Saturating;
        if ((op & 0x0F900090) == 0x01000080) return ArmOp::SignedMultiply16;
        if ((op & 0x0FC000F0) == 0x00000090) return ArmOp::Multiply;
        if ((op & 0x0F8000F0) == 0x00800090) return ArmOp::MultiplyLong;
        if ((op & 0x0FB00FF0) == 0x01000090) return ArmOp::Swap;
        // bit 7 and bit 4 both set, bits 6-5 not 00 -> halfword/signed load/store
        if ((op & 0x0E000090) == 0x00000090 && (op & 0x60) != 0)
            return ArmOp::HalfwordTransfer;
        if ((op & 0x0FBF0FFF) == 0x010F0000) return ArmOp::PsrRead;
        if ((op & 0x0FB0FFF0) == 0x0120F000) return ArmOp::PsrWrite;
        // TST/TEQ/CMP/CMN without the S bit would be pointless, so that slot
        // holds the specials above. Anything else there is undefined.
        if ((op & 0x01900000) == 0x01000000) return ArmOp::Undefined;
        return ArmOp::DataProcessing;

    case 0b001:  // data processing with an immediate (constant) operand
        if ((op & 0x0FB0F000) == 0x0320F000) return ArmOp::PsrWrite;  // MSR #imm
        if ((op & 0x01900000) == 0x01000000) return ArmOp::Undefined;
        return ArmOp::DataProcessing;

    case 0b010:  // LDR/STR, immediate offset
        return ArmOp::SingleDataTransfer;

    case 0b011:  // LDR/STR, register offset (bit 4 set = undefined)
        return (op & 0x10) ? ArmOp::Undefined : ArmOp::SingleDataTransfer;

    case 0b100:
        return ArmOp::BlockDataTransfer;

    case 0b101:
        return ArmOp::Branch;

    case 0b110:
        return ArmOp::CoprocDataTransfer;

    case 0b111:
        if (op & (1u << 24)) return ArmOp::SoftwareInterrupt;
        return (op & 0x10) ? ArmOp::CoprocRegisterTransfer : ArmOp::CoprocDataOperation;
    }
    return ArmOp::Undefined;  // unreachable - keeps the compiler happy
}

const char* name(ArmOp op) {
    switch (op) {
    case ArmOp::DataProcessing:         return "DataProcessing";
    case ArmOp::PsrRead:                return "PsrRead (MRS)";
    case ArmOp::PsrWrite:               return "PsrWrite (MSR)";
    case ArmOp::Multiply:               return "Multiply";
    case ArmOp::MultiplyLong:           return "MultiplyLong";
    case ArmOp::SignedMultiply16:       return "SignedMultiply16";
    case ArmOp::Saturating:             return "Saturating";
    case ArmOp::Swap:                   return "Swap";
    case ArmOp::HalfwordTransfer:       return "HalfwordTransfer";
    case ArmOp::BranchExchange:         return "BranchExchange (BX)";
    case ArmOp::BranchLinkExchangeReg:  return "BranchLinkExchange (BLX reg)";
    case ArmOp::CountLeadingZeros:      return "CountLeadingZeros";
    case ArmOp::Breakpoint:             return "Breakpoint";
    case ArmOp::SingleDataTransfer:     return "SingleDataTransfer";
    case ArmOp::BlockDataTransfer:      return "BlockDataTransfer";
    case ArmOp::Branch:                 return "Branch";
    case ArmOp::BranchLinkExchangeImm:  return "BranchLinkExchange (BLX imm)";
    case ArmOp::Preload:                return "Preload (PLD)";
    case ArmOp::CoprocDataTransfer:     return "CoprocDataTransfer";
    case ArmOp::CoprocDataOperation:    return "CoprocDataOperation";
    case ArmOp::CoprocRegisterTransfer: return "CoprocRegisterTransfer";
    case ArmOp::SoftwareInterrupt:      return "SoftwareInterrupt";
    case ArmOp::Undefined:              return "Undefined";
    }
    return "?";
}

}  // namespace ds
