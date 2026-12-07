// Thumb instruction execution - Step 2c.
//
// While Thumb code runs, r15 reads as the instruction's address + 4 (the
// same 2-instructions-ahead pipeline, with 2-byte instructions).
// Loads, stores and the shifter are shared with the ARM code.

#include "cpu/arm_cpu.h"
#include "cpu/arm_alu.h"
#include "cpu/thumb_decode.h"
#include <bit>

namespace ds {

using namespace alu;

namespace {
// Sign-extend the low `bits` bits of v.
int32_t sign_extend(uint32_t v, int bits) {
    int shift = 32 - bits;
    return static_cast<int32_t>(v << shift) >> shift;
}
}  // namespace

// Arithmetic helpers that also set N Z C V (most Thumb ALU ops always set flags).
uint32_t ArmCpu::thumb_add(uint32_t a, uint32_t b, uint32_t carry_in) {
    bool c_out, v_out;
    uint32_t result = add_with_flags(a, b, carry_in, c_out, v_out);
    set_nz(result);
    set_flag(psr::C, c_out);
    set_flag(psr::V, v_out);
    return result;
}

uint32_t ArmCpu::thumb_sub(uint32_t a, uint32_t b, uint32_t carry_in) {
    return thumb_add(a, ~b, carry_in);  // a - b = a + ~b + 1
}

// Each Thumb format gets its own small function; thumb_handler_table()
// (below) picks the right one straight from the top 10 bits of the opcode.
// Common fields: Rd = bits 0-2, Rs/Rb = bits 3-5.

// LSL/LSR/ASR Rd, Rs, #amount
void ArmCpu::thumb_move_shifted(uint16_t op) {
    const uint32_t rd = op & 7, rs = (op >> 3) & 7;
    bool carry = c();
    uint32_t result = shift_by_immediate((op >> 11) & 3, r[rs], (op >> 6) & 0x1F, carry);
    r[rd] = result;
    set_nz(result);
    set_flag(psr::C, carry);
}

// ADD/SUB Rd, Rs, Rn  or  Rd, Rs, #0-7
void ArmCpu::thumb_add_subtract(uint16_t op) {
    const uint32_t rd = op & 7, rs = (op >> 3) & 7;
    uint32_t field = (op >> 6) & 7;
    uint32_t b = (op & (1u << 10)) ? field : r[field];
    r[rd] = (op & (1u << 9)) ? thumb_sub(r[rs], b, 1) : thumb_add(r[rs], b, 0);
}

// MOV/CMP/ADD/SUB Rd, #0-255
void ArmCpu::thumb_immediate(uint16_t op) {
    uint32_t reg = (op >> 8) & 7, imm = op & 0xFF;
    switch ((op >> 11) & 3) {
    case 0: r[reg] = imm; set_nz(imm); break;           // MOV (C, V unchanged)
    case 1: thumb_sub(r[reg], imm, 1); break;           // CMP
    case 2: r[reg] = thumb_add(r[reg], imm, 0); break;  // ADD
    case 3: r[reg] = thumb_sub(r[reg], imm, 1); break;  // SUB
    }
}

// <op> Rd, Rs  (Rd is both input and output)
void ArmCpu::thumb_alu(uint16_t op) {
    const uint32_t rd = op & 7, rs = (op >> 3) & 7;
    const uint32_t a = r[rd], b = r[rs];
    const uint32_t cin = c() ? 1u : 0u;
    bool carry = c();
    uint32_t result;
    switch ((op >> 6) & 0xF) {
    case 0x0: result = a & b; break;                                   // AND
    case 0x1: result = a ^ b; break;                                   // EOR
    case 0x2: result = shift_by_register(0, a, b & 0xFF, carry); set_flag(psr::C, carry); break;  // LSL
    case 0x3: result = shift_by_register(1, a, b & 0xFF, carry); set_flag(psr::C, carry); break;  // LSR
    case 0x4: result = shift_by_register(2, a, b & 0xFF, carry); set_flag(psr::C, carry); break;  // ASR
    case 0x5: r[rd] = thumb_add(a, b, cin); return;                    // ADC
    case 0x6: r[rd] = thumb_sub(a, b, cin); return;                    // SBC
    case 0x7: result = shift_by_register(3, a, b & 0xFF, carry); set_flag(psr::C, carry); break;  // ROR
    case 0x8: set_nz(a & b); return;                                   // TST
    case 0x9: r[rd] = thumb_sub(0, b, 1); return;                      // NEG (0 - Rs)
    case 0xA: thumb_sub(a, b, 1); return;                              // CMP
    case 0xB: thumb_add(a, b, 0); return;                              // CMN
    case 0xC: result = a | b; break;                                   // ORR
    case 0xD: result = a * b; break;                                   // MUL
    case 0xE: result = a & ~b; break;                                  // BIC
    default:  result = ~b; break;                                      // MVN
    }
    r[rd] = result;
    set_nz(result);
}

// ADD/CMP/MOV with r8-r15 (the only way to reach them directly), BX, BLX
void ArmCpu::thumb_hi_register_bx(uint16_t op) {
    const uint32_t rd = op & 7;
    const bool arm9 = (arch_ == ArmArch::ARMv5TE);
    const uint32_t hd = rd | ((op >> 4) & 8);   // H1 adds 8 to Rd
    const uint32_t hs = ((op >> 3) & 0xF);      // H2:Rs together
    switch ((op >> 8) & 3) {
    case 0: {  // ADD (no flags)
        uint32_t result = r[hd] + r[hs];
        if (hd == 15) write_pc(result); else r[hd] = result;
        break;
    }
    case 1: thumb_sub(r[hd], r[hs], 1); break;  // CMP
    case 2:    // MOV (no flags)
        if (hd == 15) write_pc(r[hs]); else r[hd] = r[hs];
        break;
    default: {  // BX Rs / BLX Rs (ARM9: H1 set means BLX)
        uint32_t target = r[hs];
        if (arm9 && (op & 0x80)) r[14] = (pc_ + 2) | 1;
        set_flag(psr::T, bit(target, 0));  // bit 0 clear = back to ARM
        write_pc(target);
        break;
    }
    }
}

// LDR Rd, [PC, #imm*4]  (PC rounded down to 4)
void ArmCpu::thumb_pc_relative_load(uint16_t op) {
    uint32_t addr = (r[15] & ~2u) + (op & 0xFF) * 4;
    r[(op >> 8) & 7] = bus->read32(addr);
}

// STR/STRB/LDR/LDRB Rd, [Rb, Ro]
void ArmCpu::thumb_load_store_register(uint16_t op) {
    const uint32_t rd = op & 7, rs = (op >> 3) & 7;
    uint32_t addr = r[rs] + r[(op >> 6) & 7];
    switch ((op >> 10) & 3) {
    case 0: bus->write32(addr & ~3u, r[rd]); break;                   // STR
    case 1: bus->write8(addr, static_cast<uint8_t>(r[rd])); break;    // STRB
    case 2: r[rd] = load32_rotated(addr); break;                      // LDR
    case 3: r[rd] = bus->read8(addr); break;                          // LDRB
    }
}

// STRH/LDRH/LDRSB/LDRSH Rd, [Rb, Ro]
void ArmCpu::thumb_load_store_signed(uint16_t op) {
    const uint32_t rd = op & 7, rs = (op >> 3) & 7;
    uint32_t addr = r[rs] + r[(op >> 6) & 7];
    switch ((op >> 10) & 3) {
    case 0: bus->write16(addr & ~1u, static_cast<uint16_t>(r[rd])); break;  // STRH
    case 1: r[rd] = static_cast<uint32_t>(static_cast<int8_t>(bus->read8(addr))); break;  // LDRSB
    case 2: r[rd] = load16(addr); break;                                    // LDRH
    case 3: r[rd] = load16_signed(addr); break;                             // LDRSH
    }
}

// STR/LDR (offset*4), STRB/LDRB (offset*1)
void ArmCpu::thumb_load_store_immediate(uint16_t op) {
    const uint32_t rd = op & 7, rs = (op >> 3) & 7;
    const bool byte = bit(op, 12), load = bit(op, 11);
    const uint32_t imm = (op >> 6) & 0x1F;
    const uint32_t addr = r[rs] + (byte ? imm : imm * 4);
    if (load) r[rd] = byte ? bus->read8(addr) : load32_rotated(addr);
    else if (byte) bus->write8(addr, static_cast<uint8_t>(r[rd]));
    else bus->write32(addr & ~3u, r[rd]);
}

// STRH/LDRH Rd, [Rb, #imm*2]
void ArmCpu::thumb_load_store_halfword(uint16_t op) {
    const uint32_t rd = op & 7, rs = (op >> 3) & 7;
    const uint32_t addr = r[rs] + ((op >> 6) & 0x1F) * 2;
    if (bit(op, 11)) r[rd] = load16(addr);
    else bus->write16(addr & ~1u, static_cast<uint16_t>(r[rd]));
}

// STR/LDR Rd, [SP, #imm*4]
void ArmCpu::thumb_sp_relative(uint16_t op) {
    const uint32_t reg = (op >> 8) & 7;
    const uint32_t addr = r[13] + (op & 0xFF) * 4;
    if (bit(op, 11)) r[reg] = load32_rotated(addr);
    else bus->write32(addr & ~3u, r[reg]);
}

// ADD Rd, PC/SP, #imm*4
void ArmCpu::thumb_load_address(uint16_t op) {
    const uint32_t base = bit(op, 11) ? r[13] : (r[15] & ~2u);
    r[(op >> 8) & 7] = base + (op & 0xFF) * 4;
}

// ADD/SUB SP, #imm*4
void ArmCpu::thumb_adjust_sp(uint16_t op) {
    const uint32_t offset = (op & 0x7F) * 4;
    r[13] = bit(op, 7) ? r[13] - offset : r[13] + offset;
}

// PUSH {list, LR} / POP {list, PC}
void ArmCpu::thumb_push_pop(uint16_t op) {
    const bool arm9 = (arch_ == ArmArch::ARMv5TE);
    const bool pop = bit(op, 11), extra = bit(op, 8);  // extra = LR (push) / PC (pop)
    const uint32_t list = op & 0xFF;
    const uint32_t count = static_cast<uint32_t>(std::popcount(list)) + (extra ? 1u : 0u);
    if (pop) {  // POP {list, pc}: load upward from SP
        uint32_t addr = r[13];
        for (uint32_t i = 0; i < 8; i++)
            if (bit(list, i)) { r[i] = bus->read32(addr & ~3u); addr += 4; }
        uint32_t pc_value = extra ? bus->read32(addr & ~3u) : 0;
        r[13] += count * 4;
        if (extra) {
            // ARM9: bit 0 of the popped value picks ARM/Thumb.
            // ARM7: always stays in Thumb.
            if (arm9) load_pc(pc_value);
            else write_pc(pc_value);
        }
    } else {    // PUSH {list, lr}: lowest register at the lowest address
        uint32_t addr = r[13] - count * 4;
        r[13] = addr;
        for (uint32_t i = 0; i < 8; i++)
            if (bit(list, i)) { bus->write32(addr & ~3u, r[i]); addr += 4; }
        if (extra) bus->write32(addr & ~3u, r[14]);
    }
}

// LDMIA/STMIA Rb!, {list}
void ArmCpu::thumb_multiple_load_store(uint16_t op) {
    const bool arm9 = (arch_ == ArmArch::ARMv5TE);
    const bool load = bit(op, 11);
    const uint32_t rb = (op >> 8) & 7;
    uint32_t list = op & 0xFF;
    const uint32_t base = r[rb];
    uint32_t addr = base;

    if (list == 0) {  // empty list: base += 0x40; the ARM7 also moves PC
        if (!arm9) {
            if (load) { write_pc(bus->read32(addr & ~3u)); }
            else bus->write32(addr & ~3u, r[15] + 2);
        }
        r[rb] = base + 0x40;
        return;
    }

    const uint32_t new_base = base + static_cast<uint32_t>(std::popcount(list)) * 4;
    const uint32_t lowest = static_cast<uint32_t>(std::countr_zero(list));
    for (uint32_t i = 0; i < 8; i++) {
        if (!bit(list, i)) continue;
        if (load) {
            r[i] = bus->read32(addr & ~3u);
        } else {
            // Same quirk as ARM STM: the ARM7 stores the new base if Rb
            // isn't the first register; the ARM9 stores the old one.
            uint32_t value = (i == rb && !arm9 && i != lowest) ? new_base : r[i];
            bus->write32(addr & ~3u, value);
        }
        addr += 4;
    }
    // LDMIA with Rb in the list: the loaded value wins (no writeback).
    if (!load || !bit(list, rb)) r[rb] = new_base;
}

// Bcond: 8-bit signed offset * 2
void ArmCpu::thumb_conditional_branch(uint16_t op) {
    if (condition_passed((op >> 8) & 0xF))
        write_pc(r[15] + static_cast<uint32_t>(sign_extend(op & 0xFF, 8) * 2));
}

// SWI: BIOS call
void ArmCpu::thumb_software_interrupt(uint16_t op) {
    if (!(swi_hook && swi_hook(op & 0xFFu))) enter_exception(Mode::Supervisor, 0x08);
}

// B: 11-bit signed offset * 2
void ArmCpu::thumb_branch(uint16_t op) {
    write_pc(r[15] + static_cast<uint32_t>(sign_extend(op & 0x7FF, 11) * 2));
}

// BL is too far-reaching for one 16-bit instruction, so it's two:
// the first parks the high part of the offset in LR, the second adds
// the low part, jumps, and leaves the return address in LR.
void ArmCpu::thumb_long_branch_prefix(uint16_t op) {
    r[14] = r[15] + static_cast<uint32_t>(sign_extend(op & 0x7FF, 11) * 4096);
}

void ArmCpu::thumb_long_branch_suffix(uint16_t op) {
    uint32_t target = r[14] + (op & 0x7FFu) * 2;
    r[14] = (pc_ + 2) | 1;  // bit 0 set = "return to Thumb"
    write_pc(target);
}

// BLX (ARM9): same, but lands in ARM code
void ArmCpu::thumb_long_branch_exchange(uint16_t op) {
    if (arch_ != ArmArch::ARMv5TE || (op & 1)) { enter_exception(Mode::Undefined, 0x04); return; }
    uint32_t target = (r[14] + (op & 0x7FFu) * 2) & ~3u;
    r[14] = (pc_ + 2) | 1;
    set_flag(psr::T, false);
    write_pc(target);
}

// BKPT: debugger breakpoint (ARM9); undefined on the ARM7
void ArmCpu::thumb_breakpoint(uint16_t) {
    if (arch_ == ArmArch::ARMv5TE) enter_exception(Mode::Abort, 0x0C);
    else enter_exception(Mode::Undefined, 0x04);
}

void ArmCpu::thumb_undefined(uint16_t) {
    enter_exception(Mode::Undefined, 0x04);
}

// The lookup table: for each value of the top 10 bits, which handler runs.
// Filled in once at program start-up, using decode_thumb.
const std::array<ArmCpu::ThumbHandler, 1024> ArmCpu::thumb_table_ = [] {
    std::array<ThumbHandler, 1024> t{};
    for (uint32_t i = 0; i < 1024; i++) {
        switch (decode_thumb(uint16_t(i << 6))) {
        case ThumbOp::MoveShifted: t[i] = &ArmCpu::thumb_move_shifted; break;
        case ThumbOp::AddSubtract: t[i] = &ArmCpu::thumb_add_subtract; break;
        case ThumbOp::Immediate: t[i] = &ArmCpu::thumb_immediate; break;
        case ThumbOp::Alu: t[i] = &ArmCpu::thumb_alu; break;
        case ThumbOp::HiRegisterBx: t[i] = &ArmCpu::thumb_hi_register_bx; break;
        case ThumbOp::PcRelativeLoad: t[i] = &ArmCpu::thumb_pc_relative_load; break;
        case ThumbOp::LoadStoreRegister: t[i] = &ArmCpu::thumb_load_store_register; break;
        case ThumbOp::LoadStoreSigned: t[i] = &ArmCpu::thumb_load_store_signed; break;
        case ThumbOp::LoadStoreImmediate: t[i] = &ArmCpu::thumb_load_store_immediate; break;
        case ThumbOp::LoadStoreHalfword: t[i] = &ArmCpu::thumb_load_store_halfword; break;
        case ThumbOp::SpRelative: t[i] = &ArmCpu::thumb_sp_relative; break;
        case ThumbOp::LoadAddress: t[i] = &ArmCpu::thumb_load_address; break;
        case ThumbOp::AdjustSp: t[i] = &ArmCpu::thumb_adjust_sp; break;
        case ThumbOp::PushPop: t[i] = &ArmCpu::thumb_push_pop; break;
        case ThumbOp::MultipleLoadStore: t[i] = &ArmCpu::thumb_multiple_load_store; break;
        case ThumbOp::ConditionalBranch: t[i] = &ArmCpu::thumb_conditional_branch; break;
        case ThumbOp::SoftwareInterrupt: t[i] = &ArmCpu::thumb_software_interrupt; break;
        case ThumbOp::Branch: t[i] = &ArmCpu::thumb_branch; break;
        case ThumbOp::LongBranchPrefix: t[i] = &ArmCpu::thumb_long_branch_prefix; break;
        case ThumbOp::LongBranchSuffix: t[i] = &ArmCpu::thumb_long_branch_suffix; break;
        case ThumbOp::LongBranchExchange: t[i] = &ArmCpu::thumb_long_branch_exchange; break;
        case ThumbOp::Breakpoint: t[i] = &ArmCpu::thumb_breakpoint; break;
        case ThumbOp::Undefined: t[i] = &ArmCpu::thumb_undefined; break;
        }
    }
    return t;
}();

}  // namespace ds
