// ARM CPU core - Step 1: registers, status flags, modes, condition codes.
//
// The DS has two ARM processors:
//   ARM9 (ARM946E-S, ARMv5TE) - runs the game, 3D, most logic
//   ARM7 (ARM7TDMI,  ARMv4T)  - sound, touchscreen, Wi-Fi, power
// They share almost the same instruction set, so one ArmCpu class serves both.
#pragma once

#include "cpu/bus.h"
#include "cpu/cp15.h"
#include <array>
#include <cstdint>
#include <functional>

namespace ds {

// Which instruction-set version this CPU implements.
enum class ArmArch : uint8_t {
    ARMv4T,   // ARM7TDMI (the DS's ARM7)
    ARMv5TE,  // ARM946E-S (the DS's ARM9) - adds CLZ, BLX, QADD, SMLAxy, ...
};

// Processor mode. The number is what sits in the low 5 bits of CPSR.
// Each mode exists so an exception (interrupt, SWI, crash) can run with its
// own stack pointer (r13) and return address (r14) without wrecking the game's.
enum class Mode : uint8_t {
    User       = 0x10,  // normal game code
    Fiq        = 0x11,  // fast interrupt (also gets its own r8-r12)
    Irq        = 0x12,  // normal interrupt (VBlank, timers, ...)
    Supervisor = 0x13,  // SWI calls into the BIOS, and the mode after reset
    Abort      = 0x17,  // bad memory access
    Undefined  = 0x1B,  // unknown instruction
    System     = 0x1F,  // privileged, but uses User's registers
};

// Bits in the CPSR (Current Program Status Register).
namespace psr {
constexpr uint32_t N = 1u << 31;  // Negative: result's top bit was 1
constexpr uint32_t Z = 1u << 30;  // Zero: result was 0
constexpr uint32_t C = 1u << 29;  // Carry: unsigned overflow / shifter carry-out
constexpr uint32_t V = 1u << 28;  // oVerflow: signed overflow
constexpr uint32_t Q = 1u << 27;  // sticky saturation flag (ARM9 only)
constexpr uint32_t I = 1u << 7;   // 1 = IRQ disabled
constexpr uint32_t F = 1u << 6;   // 1 = FIQ disabled
constexpr uint32_t T = 1u << 5;   // 1 = Thumb state (16-bit instructions)
constexpr uint32_t MODE_MASK = 0x1F;
}

// The top 4 bits of every ARM instruction: "only run me if..."
enum class Cond : uint8_t {
    EQ, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL, NV,
};

class ArmCpu {
public:
    explicit ArmCpu(ArmArch arch = ArmArch::ARMv5TE) : arch_(arch) {}
    ArmArch arch() const { return arch_; }

    // The 16 registers the current mode can see. r13 = SP, r14 = LR, r15 = PC.
    // While an instruction runs, r15 reads as its address + 8 (see step()).
    std::array<uint32_t, 16> r{};

    Bus* bus = nullptr;  // must be set before step()
    Cp15 cp15;           // ARM9 only - the ARM7 has no CP15

    // Optional: called for every SWI (BIOS call) with its function number.
    // Return true if handled in C++ ("high-level emulation"), false to take
    // the normal exception into the real BIOS.
    std::function<bool(uint32_t number)> swi_hook;

    // Power-on state: Supervisor mode, IRQ+FIQ off, ARM state, PC at the vector.
    // ARM7 resets to 0x00000000, ARM9 to 0xFFFF0000. Exception vectors
    // (SWI, undefined, IRQ, ...) sit just after that address.
    void reset(uint32_t reset_vector);

    // Run one instruction. Returns false if it hits something not emulated
    // yet (PC is left pointing at it, and last_opcode says what it was).
    bool step();
    uint32_t last_opcode = 0;

    // Run up to `count` instructions (faster than calling step() in a loop).
    // Stops early, returning false, like step().
    bool run(int count);

    // Interrupt inputs, driven by the system (Nds) from its IE/IF/IME registers.
    //   irq_line:  an enabled interrupt is waiting (IME on, IE & IF != 0)
    //   wake_line: IE & IF != 0 - enough to wake a halted CPU, even with IME off
    bool irq_line = false;
    bool wake_line = false;
    bool halted = false;  // sleeping until an interrupt (CP15 halt, HALTCNT, BIOS Halt)

    // Bookkeeping for crashes (undefined instruction, abort), so the system
    // can notice them without checking every instruction. (IRQs and SWIs
    // are normal and don't count.)
    uint32_t fault_count = 0;
    uint32_t last_exception_vector = 0;   // where it jumped
    uint32_t last_exception_return = 0;   // the address it came from (+2/+4)

    // For BIOS calls emulated in C++ (swi_hook): run this SWI again next
    // time, e.g. "wait for interrupt" re-checks after the CPU wakes up.
    void repeat_current_instruction() { r[15] = pc_; branched_ = true; }

    uint32_t cpsr() const { return cpsr_; }
    void set_cpsr(uint32_t value);  // swaps register banks if the mode changes

    // Saved PSR: the CPSR as it was when this mode's exception hit.
    // User/System have no SPSR; reading gives CPSR, writing is ignored.
    uint32_t spsr() const;
    void set_spsr(uint32_t value);

    Mode mode() const { return static_cast<Mode>(cpsr_ & psr::MODE_MASK); }
    void set_mode(Mode m);

    bool n() const { return (cpsr_ & psr::N) != 0; }
    bool z() const { return (cpsr_ & psr::Z) != 0; }
    bool c() const { return (cpsr_ & psr::C) != 0; }
    bool v() const { return (cpsr_ & psr::V) != 0; }
    bool thumb() const { return (cpsr_ & psr::T) != 0; }
    void set_flag(uint32_t bit, bool on) { cpsr_ = on ? (cpsr_ | bit) : (cpsr_ & ~bit); }
    void set_nz(uint32_t result) {   // used by almost every ALU instruction
        set_flag(psr::N, (result >> 31) != 0);
        set_flag(psr::Z, result == 0);
    }

    // Does an instruction with this condition run, given the current flags?
    bool condition_passed(uint32_t cond) const;

private:
    // --- execution (arm_exec.cpp) ---
    bool execute_arm(uint32_t op);
    void exec_data_processing(uint32_t op);
    void exec_psr_read(uint32_t op);
    void exec_psr_write(uint32_t op);
    void exec_branch(uint32_t op);
    void exec_branch_exchange(uint32_t op, bool link);
    void exec_blx_immediate(uint32_t op);
    void exec_clz(uint32_t op);
    void exec_coprocessor_register(uint32_t op);
    // arm_exec_memory.cpp
    void exec_single_transfer(uint32_t op);
    void exec_halfword_transfer(uint32_t op);
    void exec_block_transfer(uint32_t op);
    void exec_swap(uint32_t op);
    uint32_t load32_rotated(uint32_t addr);
    uint32_t load16(uint32_t addr);
    uint32_t load16_signed(uint32_t addr);
    void load_pc(uint32_t value);  // LDR/LDM into PC (ARM9 can switch to Thumb)
    // thumb_exec.cpp - one handler per Thumb format, picked by table
    using ThumbHandler = void (ArmCpu::*)(uint16_t op);
    static const std::array<ThumbHandler, 1024> thumb_table_;  // built before main() runs
    uint32_t thumb_add(uint32_t a, uint32_t b, uint32_t carry_in);
    uint32_t thumb_sub(uint32_t a, uint32_t b, uint32_t carry_in);
    void thumb_move_shifted(uint16_t op);
    void thumb_add_subtract(uint16_t op);
    void thumb_immediate(uint16_t op);
    void thumb_alu(uint16_t op);
    void thumb_hi_register_bx(uint16_t op);
    void thumb_pc_relative_load(uint16_t op);
    void thumb_load_store_register(uint16_t op);
    void thumb_load_store_signed(uint16_t op);
    void thumb_load_store_immediate(uint16_t op);
    void thumb_load_store_halfword(uint16_t op);
    void thumb_sp_relative(uint16_t op);
    void thumb_load_address(uint16_t op);
    void thumb_adjust_sp(uint16_t op);
    void thumb_push_pop(uint16_t op);
    void thumb_multiple_load_store(uint16_t op);
    void thumb_conditional_branch(uint16_t op);
    void thumb_software_interrupt(uint16_t op);
    void thumb_branch(uint16_t op);
    void thumb_long_branch_prefix(uint16_t op);
    void thumb_long_branch_suffix(uint16_t op);
    void thumb_long_branch_exchange(uint16_t op);
    void thumb_breakpoint(uint16_t op);
    void thumb_undefined(uint16_t op);
    // arm_exec_multiply.cpp
    void exec_multiply(uint32_t op);
    void exec_multiply_long(uint32_t op);
    void exec_saturating(uint32_t op);
    void exec_signed_multiply16(uint32_t op);
    void enter_exception(Mode m, uint32_t vector_offset);
    void enter_exception(Mode m, uint32_t vector_offset, uint32_t return_addr);
    void write_pc(uint32_t addr);  // jump: aligns the address, ends the step

    ArmArch arch_;
    uint32_t exception_base_ = 0;
    uint32_t pc_ = 0;          // address of the instruction being executed
    bool branched_ = false;    // did this instruction write r15?

    // Which set of banked registers each mode uses. User and System share one.
    enum Bank { BankUsr, BankFiq, BankIrq, BankSvc, BankAbt, BankUnd, BankCount };
    static Bank bank_of(Mode m);
    void swap_banks(Mode from, Mode to);

    uint32_t cpsr_ = 0;
    std::array<uint32_t, 5> usr_r8_12_{};  // r8-r12 for every mode except FIQ
    std::array<uint32_t, 5> fiq_r8_12_{};  // FIQ's private r8-r12
    std::array<std::array<uint32_t, 2>, BankCount> r13_r14_{};  // SP, LR per bank
    std::array<uint32_t, BankCount> spsr_{};
};

}  // namespace ds
