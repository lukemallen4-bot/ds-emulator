// ARM multiply instructions: MUL/MLA, the 64-bit long multiplies, and the
// ARM9's DSP extras (saturating math and 16-bit signed multiplies) that
// games use for sound mixing and 3D math.

#include "cpu/arm_cpu.h"
#include "cpu/arm_alu.h"
#include <cstdint>
#include <limits>

namespace ds {

using namespace alu;

namespace {

// Clamp a 64-bit result into the signed 32-bit range instead of wrapping.
// (Sound that wraps around makes a loud crack; sound that clamps doesn't.)
int32_t saturate(int64_t v, bool& saturated) {
    constexpr int64_t lo = std::numeric_limits<int32_t>::min();
    constexpr int64_t hi = std::numeric_limits<int32_t>::max();
    if (v > hi) { saturated = true; return static_cast<int32_t>(hi); }
    if (v < lo) { saturated = true; return static_cast<int32_t>(lo); }
    return static_cast<int32_t>(v);
}

// Top or bottom 16 bits of a register, as a signed number.
int32_t half(uint32_t v, bool top) {
    return static_cast<int16_t>(static_cast<uint16_t>(top ? (v >> 16) : v));
}

}  // namespace

// MUL Rd, Rm, Rs   /   MLA Rd, Rm, Rs, Rn  (Rd = Rm*Rs + Rn)
// Note the register fields are in unusual places compared to other
// instructions: Rd is in bits 19-16 here.
void ArmCpu::exec_multiply(uint32_t op) {
    const uint32_t rd = (op >> 16) & 0xF, rn = (op >> 12) & 0xF;
    const uint32_t rs = (op >> 8) & 0xF, rm = op & 0xF;
    uint32_t result = r[rm] * r[rs];
    if (bit(op, 21)) result += r[rn];
    r[rd] = result;
    // C is left alone. (The ARM7 actually scrambles C here, but nothing
    // depends on the garbage value.)
    if (bit(op, 20)) set_nz(result);
}

// UMULL / UMLAL / SMULL / SMLAL: 32 x 32 -> 64-bit result in RdHi:RdLo.
void ArmCpu::exec_multiply_long(uint32_t op) {
    const bool is_signed = bit(op, 22), accumulate = bit(op, 21);
    const uint32_t rd_hi = (op >> 16) & 0xF, rd_lo = (op >> 12) & 0xF;
    const uint32_t rs = (op >> 8) & 0xF, rm = op & 0xF;

    uint64_t result;
    if (is_signed)
        result = static_cast<uint64_t>(int64_t(static_cast<int32_t>(r[rm])) *
                                       int64_t(static_cast<int32_t>(r[rs])));
    else
        result = uint64_t(r[rm]) * r[rs];
    if (accumulate) result += (uint64_t(r[rd_hi]) << 32) | r[rd_lo];

    r[rd_lo] = static_cast<uint32_t>(result);
    r[rd_hi] = static_cast<uint32_t>(result >> 32);
    if (bit(op, 20)) {
        set_flag(psr::N, (result >> 63) != 0);
        set_flag(psr::Z, result == 0);
    }
}

// QADD / QSUB / QDADD / QDSUB (ARM9): signed add/subtract that clamps
// instead of overflowing, and sets the sticky Q flag when it clamps.
// The "D" versions double Rn first (also clamped).
void ArmCpu::exec_saturating(uint32_t op) {
    const uint32_t kind = (op >> 21) & 3;  // 0 QADD, 1 QSUB, 2 QDADD, 3 QDSUB
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF, rm = op & 0xF;
    bool saturated = false;

    int64_t b = static_cast<int32_t>(r[rn]);
    if (kind & 2) b = saturate(b * 2, saturated);
    int64_t a = static_cast<int32_t>(r[rm]);
    int64_t result = (kind & 1) ? a - b : a + b;

    r[rd] = static_cast<uint32_t>(saturate(result, saturated));
    if (saturated) set_flag(psr::Q, true);
}

// The ARM9's 16-bit signed multiplies. x/y pick the bottom (B) or top (T)
// half of each register, e.g. SMULBT = bottom of Rm times top of Rs.
//   SMLAxy  Rd = Rm.x * Rs.y + Rn            (Q set if the add overflows)
//   SMLAWy  Rd = (Rm * Rs.y) >> 16 + Rn      (Q set if the add overflows)
//   SMULWy  Rd = (Rm * Rs.y) >> 16
//   SMLALxy RdHi:RdLo += Rm.x * Rs.y         (64-bit)
//   SMULxy  Rd = Rm.x * Rs.y
void ArmCpu::exec_signed_multiply16(uint32_t op) {
    const uint32_t kind = (op >> 21) & 3;
    const uint32_t rd = (op >> 16) & 0xF, rn = (op >> 12) & 0xF;
    const uint32_t rs = (op >> 8) & 0xF, rm = op & 0xF;
    const bool x = bit(op, 5), y = bit(op, 6);
    const int32_t rs_half = half(r[rs], y);

    // Add for SMLA*: wraps like normal, but flags Q if it overflowed.
    auto add_q = [&](int64_t product) {
        int64_t sum = product + static_cast<int32_t>(r[rn]);
        if (sum != static_cast<int32_t>(sum)) set_flag(psr::Q, true);
        r[rd] = static_cast<uint32_t>(sum);
    };

    switch (kind) {
    case 0:  // SMLAxy
        add_q(int64_t(half(r[rm], x)) * rs_half);
        break;
    case 1: {  // SMLAWy (x=0) / SMULWy (x=1)
        int64_t product = (int64_t(static_cast<int32_t>(r[rm])) * rs_half) >> 16;
        if (x) r[rd] = static_cast<uint32_t>(product);
        else add_q(product);
        break;
    }
    case 2: {  // SMLALxy: RdHi is in bits 19-16, RdLo in bits 15-12
        uint64_t acc = (uint64_t(r[rd]) << 32) | r[rn];
        acc += static_cast<uint64_t>(int64_t(half(r[rm], x)) * rs_half);
        r[rn] = static_cast<uint32_t>(acc);
        r[rd] = static_cast<uint32_t>(acc >> 32);
        break;
    }
    default:  // SMULxy
        r[rd] = static_cast<uint32_t>(half(r[rm], x) * rs_half);
        break;
    }
}

}  // namespace ds
