#include "cpu/thumb_decode.h"

namespace ds {

// Thumb is much tidier than ARM: the top 3 bits pick a family, then a few
// more bits pick the format. No overlapping special cases.
ThumbOp decode_thumb(uint16_t op) {
    switch (op >> 13) {
    case 0b000:
        return ((op >> 11) & 3) == 3 ? ThumbOp::AddSubtract : ThumbOp::MoveShifted;
    case 0b001:
        return ThumbOp::Immediate;
    case 0b010:
        if ((op >> 10) == 0b010000) return ThumbOp::Alu;
        if ((op >> 10) == 0b010001) return ThumbOp::HiRegisterBx;
        if ((op >> 11) == 0b01001)  return ThumbOp::PcRelativeLoad;
        return (op & (1u << 9)) ? ThumbOp::LoadStoreSigned : ThumbOp::LoadStoreRegister;
    case 0b011:
        return ThumbOp::LoadStoreImmediate;
    case 0b100:
        return (op & (1u << 12)) ? ThumbOp::SpRelative : ThumbOp::LoadStoreHalfword;
    case 0b101:
        if (!(op & (1u << 12)))        return ThumbOp::LoadAddress;
        if ((op >> 8) == 0xB0)         return ThumbOp::AdjustSp;
        if ((op & 0x0600) == 0x0400)   return ThumbOp::PushPop;     // 1011 x10x
        if ((op >> 8) == 0xBE)         return ThumbOp::Breakpoint;
        return ThumbOp::Undefined;
    case 0b110:
        if (!(op & (1u << 12)))        return ThumbOp::MultipleLoadStore;
        if (((op >> 8) & 0xF) == 0xF)  return ThumbOp::SoftwareInterrupt;
        if (((op >> 8) & 0xF) == 0xE)  return ThumbOp::Undefined;   // "always" isn't allowed here
        return ThumbOp::ConditionalBranch;
    default:  // 0b111
        switch ((op >> 11) & 3) {
        case 0:  return ThumbOp::Branch;
        case 1:  return ThumbOp::LongBranchExchange;
        case 2:  return ThumbOp::LongBranchPrefix;
        default: return ThumbOp::LongBranchSuffix;
        }
    }
}

const char* name(ThumbOp op) {
    switch (op) {
    case ThumbOp::MoveShifted:        return "MoveShifted";
    case ThumbOp::AddSubtract:        return "AddSubtract";
    case ThumbOp::Immediate:          return "Immediate";
    case ThumbOp::Alu:                return "Alu";
    case ThumbOp::HiRegisterBx:       return "HiRegisterBx";
    case ThumbOp::PcRelativeLoad:     return "PcRelativeLoad";
    case ThumbOp::LoadStoreRegister:  return "LoadStoreRegister";
    case ThumbOp::LoadStoreSigned:    return "LoadStoreSigned";
    case ThumbOp::LoadStoreImmediate: return "LoadStoreImmediate";
    case ThumbOp::LoadStoreHalfword:  return "LoadStoreHalfword";
    case ThumbOp::SpRelative:         return "SpRelative";
    case ThumbOp::LoadAddress:        return "LoadAddress";
    case ThumbOp::AdjustSp:           return "AdjustSp";
    case ThumbOp::PushPop:            return "PushPop";
    case ThumbOp::MultipleLoadStore:  return "MultipleLoadStore";
    case ThumbOp::ConditionalBranch:  return "ConditionalBranch";
    case ThumbOp::SoftwareInterrupt:  return "SoftwareInterrupt";
    case ThumbOp::Branch:             return "Branch";
    case ThumbOp::LongBranchPrefix:   return "LongBranchPrefix (BL hi)";
    case ThumbOp::LongBranchSuffix:   return "LongBranchSuffix (BL lo)";
    case ThumbOp::LongBranchExchange: return "LongBranchExchange (BLX lo)";
    case ThumbOp::Breakpoint:         return "Breakpoint";
    case ThumbOp::Undefined:          return "Undefined";
    }
    return "?";
}

}  // namespace ds
