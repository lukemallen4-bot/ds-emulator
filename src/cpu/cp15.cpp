#include "cpu/cp15.h"

namespace ds {

uint32_t Cp15::read(uint32_t crn, uint32_t crm, uint32_t opc2) const {
    if (crn == 0 && crm == 0 && opc2 == 0) return 0x41059461;  // ID: ARM946E-S
    if (crn == 0 && crm == 0 && opc2 == 1) return 0x0F0D2112;  // cache sizes
    if (crn == 1 && crm == 0 && opc2 == 0) return control;
    if (crn == 9 && crm == 1 && opc2 == 0) return dtcm_region;
    if (crn == 9 && crm == 1 && opc2 == 1) return itcm_region;
    auto it = regs_.find(key(crn, crm, opc2));
    return it == regs_.end() ? 0 : it->second;
}

void Cp15::write(uint32_t crn, uint32_t crm, uint32_t opc2, uint32_t value) {
    if (crn == 0) return;  // ID registers are read-only
    if (crn == 1 && crm == 0 && opc2 == 0) { control = value; update_tcm(); return; }
    if (crn == 9 && crm == 1 && opc2 == 0) { dtcm_region = value; update_tcm(); return; }
    if (crn == 9 && crm == 1 && opc2 == 1) { itcm_region = value; update_tcm(); return; }
    if (crn == 7) {
        // c7 = cache maintenance (we have no cache to clean). Two encodings
        // mean "halt until an interrupt" - the DS's power-saving idle.
        if ((crm == 0 && opc2 == 4) || (crm == 8 && opc2 == 2)) halted = true;
        return;
    }
    regs_[key(crn, crm, opc2)] = value;
}

void Cp15::update_tcm() {
    itcm_limit = (control & (1u << 18)) ? region_size(itcm_region) : 0;
    dtcm_limit = (control & (1u << 16)) ? region_size(dtcm_region) : 0;
    dtcm_base = dtcm_region & 0xFFFFF000u;
}

}  // namespace ds
