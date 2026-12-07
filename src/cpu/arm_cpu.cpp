#include "cpu/arm_cpu.h"

namespace ds {

void ArmCpu::reset(uint32_t reset_vector) {
    r.fill(0);
    usr_r8_12_.fill(0);
    fiq_r8_12_.fill(0);
    for (auto& b : r13_r14_) b.fill(0);
    spsr_.fill(0);
    // Set directly (no bank swap): there is no "previous mode" at power-on.
    cpsr_ = static_cast<uint32_t>(Mode::Supervisor) | psr::I | psr::F;
    r[15] = reset_vector;
    exception_base_ = reset_vector;
    cp15 = Cp15{};
}

ArmCpu::Bank ArmCpu::bank_of(Mode m) {
    switch (m) {
    case Mode::Fiq:        return BankFiq;
    case Mode::Irq:        return BankIrq;
    case Mode::Supervisor: return BankSvc;
    case Mode::Abort:      return BankAbt;
    case Mode::Undefined:  return BankUnd;
    default:               return BankUsr;  // User, System (and invalid values)
    }
}

// Changing mode = put away the old mode's private registers and bring out
// the new mode's. The game's SP/LR are safe in the User bank while an
// interrupt handler uses its own.
void ArmCpu::swap_banks(Mode from, Mode to) {
    Bank bf = bank_of(from), bt = bank_of(to);
    if (bf == bt) return;

    auto& save_r8 = (bf == BankFiq) ? fiq_r8_12_ : usr_r8_12_;
    for (int i = 0; i < 5; i++) save_r8[i] = r[8 + i];
    r13_r14_[bf] = { r[13], r[14] };

    auto& load_r8 = (bt == BankFiq) ? fiq_r8_12_ : usr_r8_12_;
    for (int i = 0; i < 5; i++) r[8 + i] = load_r8[i];
    r[13] = r13_r14_[bt][0];
    r[14] = r13_r14_[bt][1];
}

void ArmCpu::set_cpsr(uint32_t value) {
    swap_banks(mode(), static_cast<Mode>(value & psr::MODE_MASK));
    cpsr_ = value;
}

void ArmCpu::set_mode(Mode m) {
    set_cpsr((cpsr_ & ~psr::MODE_MASK) | static_cast<uint32_t>(m));
}

uint32_t ArmCpu::spsr() const {
    Bank b = bank_of(mode());
    return (b == BankUsr) ? cpsr_ : spsr_[b];
}

void ArmCpu::set_spsr(uint32_t value) {
    Bank b = bank_of(mode());
    if (b != BankUsr) spsr_[b] = value;
}

bool ArmCpu::condition_passed(uint32_t cond) const {
    switch (static_cast<Cond>(cond & 0xF)) {
    case Cond::EQ: return z();                    // equal
    case Cond::NE: return !z();                   // not equal
    case Cond::CS: return c();                    // unsigned >=
    case Cond::CC: return !c();                   // unsigned <
    case Cond::MI: return n();                    // negative
    case Cond::PL: return !n();                   // positive or zero
    case Cond::VS: return v();                    // overflow
    case Cond::VC: return !v();                   // no overflow
    case Cond::HI: return c() && !z();            // unsigned >
    case Cond::LS: return !c() || z();            // unsigned <=
    case Cond::GE: return n() == v();             // signed >=
    case Cond::LT: return n() != v();             // signed <
    case Cond::GT: return !z() && n() == v();     // signed >
    case Cond::LE: return z() || n() != v();      // signed <=
    case Cond::AL: return true;                   // always
    case Cond::NV: return false;  // "never" - ARM9 reuses this for special ops (decoder handles it)
    }
    return false;
}

}  // namespace ds
