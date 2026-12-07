#include "cpu/cp15.h"

namespace ds {

uint32_t Cp15::read(uint32_t crn, uint32_t crm, uint32_t opc2) const {
    if (crn == 0 && crm == 0 && opc2 == 0) return 0x41059461;  // ID: ARM946E-S
    if (crn == 0 && crm == 0 && opc2 == 1) return 0x0F0D2112;  // cache sizes
    if (crn == 1 && crm == 0 && opc2 == 0) return control;
    auto it = regs_.find(key(crn, crm, opc2));
    return it == regs_.end() ? 0 : it->second;
}

void Cp15::write(uint32_t crn, uint32_t crm, uint32_t opc2, uint32_t value) {
    if (crn == 0) return;  // ID registers are read-only
    if (crn == 1 && crm == 0 && opc2 == 0) { control = value; return; }
    if (crn == 7) {
        // c7 = cache maintenance (we have no cache to clean). Two encodings
        // mean "halt until an interrupt" - the DS's power-saving idle.
        if ((crm == 0 && opc2 == 4) || (crm == 8 && opc2 == 2)) halted = true;
        return;
    }
    regs_[key(crn, crm, opc2)] = value;
}

}  // namespace ds
