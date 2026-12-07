// Building blocks shared by the ARM (and later Thumb) instruction code:
// the barrel shifter and add-with-flags.
#pragma once

#include <bit>
#include <cstdint>

namespace ds::alu {

inline bool bit(uint32_t v, uint32_t n) { return ((v >> n) & 1) != 0; }

// ---------------------------------------------------------------------------
// The barrel shifter. Almost every ARM instruction can shift its second
// operand for free on the way into the ALU. The bit shifted out last becomes
// the "shifter carry", which logical instructions (AND, MOV, ...) put in C.
//
// type: 0 = LSL (shift left), 1 = LSR (shift right, fill 0),
//       2 = ASR (shift right, copy sign bit), 3 = ROR (rotate right)
// ---------------------------------------------------------------------------

// Shift amount written in the instruction (0-31). Amount 0 has special
// meanings, because "LSR #0" would be pointless: it means LSR #32, ASR #32,
// and ROR #0 means RRX (rotate right by one THROUGH the carry flag).
inline uint32_t shift_by_immediate(uint32_t type, uint32_t v, uint32_t amount, bool& carry) {
    switch (type) {
    case 0:  // LSL
        if (amount == 0) return v;  // plain register, carry unchanged
        carry = bit(v, 32 - amount);
        return v << amount;
    case 1:  // LSR
        if (amount == 0) { carry = bit(v, 31); return 0; }  // LSR #32
        carry = bit(v, amount - 1);
        return v >> amount;
    case 2:  // ASR
        if (amount == 0) { carry = bit(v, 31); return carry ? 0xFFFFFFFFu : 0; }  // ASR #32
        carry = bit(v, amount - 1);
        return static_cast<uint32_t>(static_cast<int32_t>(v) >> amount);
    default: {  // ROR
        if (amount == 0) {  // RRX
            uint32_t old_carry = carry ? 1u : 0u;
            carry = bit(v, 0);
            return (old_carry << 31) | (v >> 1);
        }
        carry = bit(v, amount - 1);
        return std::rotr(v, static_cast<int>(amount));
    }
    }
}

// Shift amount taken from a register (bottom 8 bits, so 0-255). Here 0 really
// means "no shift", and amounts of 32+ follow their own rules.
inline uint32_t shift_by_register(uint32_t type, uint32_t v, uint32_t amount, bool& carry) {
    if (amount == 0) return v;
    switch (type) {
    case 0:  // LSL
        if (amount < 32) { carry = bit(v, 32 - amount); return v << amount; }
        carry = (amount == 32) && bit(v, 0);
        return 0;
    case 1:  // LSR
        if (amount < 32) { carry = bit(v, amount - 1); return v >> amount; }
        carry = (amount == 32) && bit(v, 31);
        return 0;
    case 2:  // ASR
        if (amount < 32) {
            carry = bit(v, amount - 1);
            return static_cast<uint32_t>(static_cast<int32_t>(v) >> amount);
        }
        carry = bit(v, 31);
        return carry ? 0xFFFFFFFFu : 0;
    default: {  // ROR
        amount &= 31;
        if (amount == 0) { carry = bit(v, 31); return v; }  // ROR by 32, 64, ...
        carry = bit(v, amount - 1);
        return std::rotr(v, static_cast<int>(amount));
    }
    }
}

// a + b + carry_in, reporting the carry (unsigned overflow) and
// overflow (signed overflow) flags. Subtraction reuses this:
// a - b  ==  a + ~b + 1, and then C=1 means "no borrow".
inline uint32_t add_with_flags(uint32_t a, uint32_t b, uint32_t carry_in, bool& c, bool& v) {
    uint64_t wide = uint64_t(a) + b + carry_in;
    uint32_t result = static_cast<uint32_t>(wide);
    c = (wide >> 32) != 0;
    // Signed overflow: a and b had the same sign, but the result doesn't.
    v = bit(~(a ^ b) & (a ^ result), 31);
    return result;
}

}  // namespace ds::alu
