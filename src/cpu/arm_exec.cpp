// ARM instruction execution: the fetch/execute loop, ALU (data processing),
// MRS/MSR, branches, CLZ, exceptions and the CP15 coprocessor.
// Loads/stores are in arm_exec_memory.cpp, multiplies in arm_exec_multiply.cpp.

#include "cpu/arm_cpu.h"
#include "cpu/arm_alu.h"
#include "cpu/arm_decode.h"
#include <bit>

namespace ds {

using namespace alu;

// ---------------------------------------------------------------------------

bool ArmCpu::step() {
    if (halted) {
        if (!wake_line) return true;  // still asleep
        halted = false;
    }
    // An interrupt is taken between instructions, if IRQs aren't masked
    // (CPSR I bit). It returns with "SUBS pc, lr, #4", so LR = next + 4.
    if (irq_line && !(cpsr_ & psr::I)) {
        enter_exception(Mode::Irq, 0x18, r[15] + 4);
        return true;
    }

    // The real ARM fetches 2 instructions ahead of the one it's executing
    // (a 3-stage pipeline), so any instruction that reads r15 sees its own
    // address + 8 in ARM state, + 4 in Thumb state. Games depend on this.
    pc_ = r[15];
    branched_ = false;
    bool ok = true;

    if (thumb()) {
        uint16_t op = bus->read16(pc_ & ~1u);
        last_opcode = op;
        r[15] = pc_ + 4;
        (this->*thumb_table_[op >> 6])(op);  // every Thumb opcode is handled
        if (!branched_) r[15] = pc_ + 2;
    } else {
        uint32_t op = bus->read32(pc_ & ~3u);
        last_opcode = op;
        r[15] = pc_ + 8;
        uint32_t cond = op >> 28;
        bool run_it = (cond == 0xF) ? (arch_ == ArmArch::ARMv5TE)  // ARM9: special ops
                                    : condition_passed(cond);       // ARM7: 1111 = never
        if (run_it) ok = execute_arm(op);
        if (ok && !branched_) r[15] = pc_ + 4;
    }

    if (!ok) r[15] = pc_;  // stop on the unknown instruction
    return ok;
}

bool ArmCpu::run(int count) {
    for (int i = 0; i < count; i++)
        if (!step()) return false;
    return true;
}

bool ArmCpu::execute_arm(uint32_t op) {
    ArmOp kind = decode_arm(op);

    // ARMv5-only instructions don't exist on the ARM7.
    if (arch_ == ArmArch::ARMv4T) {
        switch (kind) {
        case ArmOp::SignedMultiply16: case ArmOp::Saturating:
        case ArmOp::BranchLinkExchangeReg: case ArmOp::CountLeadingZeros:
        case ArmOp::Breakpoint: case ArmOp::BranchLinkExchangeImm: case ArmOp::Preload:
            kind = ArmOp::Undefined;
            break;
        default: break;
        }
    }

    switch (kind) {
    case ArmOp::DataProcessing:        exec_data_processing(op); return true;
    case ArmOp::PsrRead:               exec_psr_read(op); return true;
    case ArmOp::PsrWrite:              exec_psr_write(op); return true;
    case ArmOp::Branch:                exec_branch(op); return true;
    case ArmOp::BranchExchange:        exec_branch_exchange(op, false); return true;
    case ArmOp::BranchLinkExchangeReg: exec_branch_exchange(op, true); return true;
    case ArmOp::BranchLinkExchangeImm: exec_blx_immediate(op); return true;
    case ArmOp::CountLeadingZeros:     exec_clz(op); return true;
    case ArmOp::Preload:               return true;  // cache hint - nothing to do
    case ArmOp::SingleDataTransfer:    exec_single_transfer(op); return true;
    case ArmOp::HalfwordTransfer:      exec_halfword_transfer(op); return true;
    case ArmOp::BlockDataTransfer:     exec_block_transfer(op); return true;
    case ArmOp::Swap:                  exec_swap(op); return true;
    case ArmOp::Multiply:              exec_multiply(op); return true;
    case ArmOp::MultiplyLong:          exec_multiply_long(op); return true;
    case ArmOp::Saturating:            exec_saturating(op); return true;
    case ArmOp::SignedMultiply16:      exec_signed_multiply16(op); return true;
    case ArmOp::CoprocRegisterTransfer: exec_coprocessor_register(op); return true;
    case ArmOp::Breakpoint:            enter_exception(Mode::Abort, 0x0C); return true;
    case ArmOp::SoftwareInterrupt:
        // The DS BIOS reads its function number from bits 16-23 in ARM code.
        if (!(swi_hook && swi_hook((op >> 16) & 0xFF))) enter_exception(Mode::Supervisor, 0x08);
        return true;
    // The DS has no coprocessors that use LDC/STC/CDP, so those are undefined.
    case ArmOp::CoprocDataTransfer:
    case ArmOp::CoprocDataOperation:
    case ArmOp::Undefined:             enter_exception(Mode::Undefined, 0x04); return true;
    }
    return false;
}

void ArmCpu::write_pc(uint32_t addr) {
    // ARM instructions sit on 4-byte boundaries, Thumb on 2-byte.
    r[15] = thumb() ? (addr & ~1u) : (addr & ~3u);
    branched_ = true;
}

// Exceptions (SWI, undefined instruction, and later IRQ) all work the same
// way: remember where we were and what the flags were, switch mode, disable
// IRQs, and jump to a fixed address (the "vector") where the BIOS takes over.
void ArmCpu::enter_exception(Mode m, uint32_t vector_offset) {
    // SWI / undefined / BKPT: return to the instruction after this one.
    enter_exception(m, vector_offset, pc_ + (thumb() ? 2 : 4));
}

void ArmCpu::enter_exception(Mode m, uint32_t vector_offset, uint32_t return_addr) {
    uint32_t old_cpsr = cpsr_;
    if (m == Mode::Undefined || m == Mode::Abort) {
        fault_count++;
        last_exception_vector = exception_base_ + vector_offset;
        last_exception_return = return_addr;
    }
    set_mode(m);
    set_spsr(old_cpsr);
    r[14] = return_addr;
    cpsr_ = (cpsr_ & ~psr::T) | psr::I;  // ARM state, IRQs off
    write_pc(exception_base_ + vector_offset);
}

// ---------------------------------------------------------------------------
// Data processing: cond 00 I opcode S Rn Rd operand2
// ---------------------------------------------------------------------------
void ArmCpu::exec_data_processing(uint32_t op) {
    const bool imm = bit(op, 25);
    const bool set_flags = bit(op, 20);
    const uint32_t opcode = (op >> 21) & 0xF;
    const uint32_t rn = (op >> 16) & 0xF;
    const uint32_t rd = (op >> 12) & 0xF;

    // When the shift amount comes from a register, the instruction takes an
    // extra cycle - and r15 reads one instruction further ahead (+12).
    const bool reg_shift = !imm && bit(op, 4);
    auto read = [&](uint32_t i) { return (i == 15 && reg_shift) ? r[15] + 4 : r[i]; };

    // --- operand 2, through the barrel shifter ---
    bool shifter_carry = c();
    uint32_t op2;
    if (imm) {
        // 8-bit value rotated right by twice a 4-bit amount: covers 0xFF000000,
        // 0x3FC, etc. with only 12 bits of instruction.
        uint32_t rotate = ((op >> 8) & 0xF) * 2;
        op2 = std::rotr(op & 0xFF, static_cast<int>(rotate));
        if (rotate != 0) shifter_carry = bit(op2, 31);
    } else {
        uint32_t type = (op >> 5) & 3;
        uint32_t rm = read(op & 0xF);
        if (reg_shift)
            op2 = shift_by_register(type, rm, r[(op >> 8) & 0xF] & 0xFF, shifter_carry);
        else
            op2 = shift_by_immediate(type, rm, (op >> 7) & 0x1F, shifter_carry);
    }

    // --- the ALU ---
    const uint32_t a = read(rn);
    const uint32_t carry_in = c() ? 1u : 0u;
    uint32_t result = 0;
    bool arithmetic = false, write_result = true;
    bool c_out = false, v_out = false;

    switch (opcode) {
    case 0x0: result = a & op2; break;                                         // AND
    case 0x1: result = a ^ op2; break;                                         // EOR
    case 0x2: result = add_with_flags(a, ~op2, 1, c_out, v_out); arithmetic = true; break;        // SUB
    case 0x3: result = add_with_flags(op2, ~a, 1, c_out, v_out); arithmetic = true; break;        // RSB
    case 0x4: result = add_with_flags(a, op2, 0, c_out, v_out); arithmetic = true; break;         // ADD
    case 0x5: result = add_with_flags(a, op2, carry_in, c_out, v_out); arithmetic = true; break;  // ADC
    case 0x6: result = add_with_flags(a, ~op2, carry_in, c_out, v_out); arithmetic = true; break; // SBC
    case 0x7: result = add_with_flags(op2, ~a, carry_in, c_out, v_out); arithmetic = true; break; // RSC
    case 0x8: result = a & op2; write_result = false; break;                   // TST
    case 0x9: result = a ^ op2; write_result = false; break;                   // TEQ
    case 0xA: result = add_with_flags(a, ~op2, 1, c_out, v_out); arithmetic = true; write_result = false; break; // CMP
    case 0xB: result = add_with_flags(a, op2, 0, c_out, v_out); arithmetic = true; write_result = false; break;  // CMN
    case 0xC: result = a | op2; break;                                         // ORR
    case 0xD: result = op2; break;                                             // MOV
    case 0xE: result = a & ~op2; break;                                        // BIC
    case 0xF: result = ~op2; break;                                            // MVN
    }

    if (write_result && rd == 15) {
        // "MOVS pc, lr" / "SUBS pc, lr, #4": the S bit with PC as destination
        // means "return from exception" - restore the flags and mode too.
        if (set_flags) set_cpsr(spsr());
        write_pc(result);
        return;
    }
    if (write_result) r[rd] = result;

    if (set_flags) {
        set_nz(result);
        if (arithmetic) {
            set_flag(psr::C, c_out);
            set_flag(psr::V, v_out);
        } else {
            set_flag(psr::C, shifter_carry);  // logical ops: V unchanged
        }
    }
}

// MRS Rd, CPSR/SPSR
void ArmCpu::exec_psr_read(uint32_t op) {
    r[(op >> 12) & 0xF] = bit(op, 22) ? spsr() : cpsr_;
}

// MSR CPSR/SPSR_<fields>, Rm or #imm
void ArmCpu::exec_psr_write(uint32_t op) {
    uint32_t value = bit(op, 25)
        ? std::rotr(op & 0xFF, static_cast<int>(((op >> 8) & 0xF) * 2))
        : r[op & 0xF];

    // Field mask: which bytes of the PSR to change.
    uint32_t mask = 0;
    if (bit(op, 16)) mask |= 0x000000FF;  // c: control (mode, I, F, T)
    if (bit(op, 17)) mask |= 0x0000FF00;  // x: extension (unused)
    if (bit(op, 18)) mask |= 0x00FF0000;  // s: status (unused)
    if (bit(op, 19)) mask |= 0xFF000000;  // f: flags (N Z C V Q)

    if (bit(op, 22)) {
        set_spsr((spsr() & ~mask) | (value & mask));
    } else {
        // User mode can only change the flags - otherwise a game could
        // give itself privileges just by writing the mode bits.
        if (mode() == Mode::User) mask &= 0xFF000000;
        set_cpsr((cpsr_ & ~mask) | (value & mask));
    }
}

// B / BL: 24-bit signed word offset, relative to PC+8.
void ArmCpu::exec_branch(uint32_t op) {
    // Shift the 24 bits to the top, then arithmetic-shift back down by 6:
    // sign-extends AND multiplies by 4 in one move.
    int32_t offset = static_cast<int32_t>(op << 8) >> 6;
    if (bit(op, 24)) r[14] = pc_ + 4;  // BL: save return address in LR
    write_pc(r[15] + static_cast<uint32_t>(offset));
}

// BX Rm / BLX Rm: jump to an address in a register. Bit 0 of the address
// picks the instruction set: 1 = Thumb, 0 = ARM.
void ArmCpu::exec_branch_exchange(uint32_t op, bool link) {
    uint32_t target = r[op & 0xF];
    if (link) r[14] = pc_ + 4;
    set_flag(psr::T, bit(target, 0));
    write_pc(target);
}

// BLX label (ARM9): branch with link, always switching to Thumb. Bit 24 adds
// 2 to the target so it can land on any halfword.
void ArmCpu::exec_blx_immediate(uint32_t op) {
    int32_t offset = static_cast<int32_t>(op << 8) >> 6;
    uint32_t target = r[15] + static_cast<uint32_t>(offset) + (bit(op, 24) ? 2u : 0u);
    r[14] = pc_ + 4;
    set_flag(psr::T, true);
    write_pc(target);
}

// CLZ Rd, Rm (ARM9): count leading zero bits. Handy for division routines.
void ArmCpu::exec_clz(uint32_t op) {
    r[(op >> 12) & 0xF] = static_cast<uint32_t>(std::countl_zero(r[op & 0xF]));
}

// MRC / MCR: move a value between an ARM register and a coprocessor.
// Only the ARM9's CP15 exists; anything else is an undefined instruction.
void ArmCpu::exec_coprocessor_register(uint32_t op) {
    uint32_t cp = (op >> 8) & 0xF;
    if (arch_ != ArmArch::ARMv5TE || cp != 15) {
        enter_exception(Mode::Undefined, 0x04);
        return;
    }
    uint32_t crn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF;
    uint32_t opc2 = (op >> 5) & 7, crm = op & 0xF;
    if (bit(op, 20)) {  // MRC: coprocessor -> ARM register
        uint32_t value = cp15.read(crn, crm, opc2);
        if (rd == 15) cpsr_ = (cpsr_ & 0x0FFFFFFF) | (value & 0xF0000000);  // into flags
        else r[rd] = value;
    } else {            // MCR: ARM register -> coprocessor
        cp15.write(crn, crm, opc2, rd == 15 ? r[15] + 4 : r[rd]);
        if (cp15.halted) { cp15.halted = false; halted = true; }  // "wait for interrupt"
        if (crn == 1)   // control bit 13 moves the exception vectors
            exception_base_ = bit(cp15.control, 13) ? 0xFFFF0000u : 0;
    }
}

}  // namespace ds
