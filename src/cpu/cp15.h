// CP15: the ARM9's "system control coprocessor". Games talk to it with
// MRC/MCR instructions to set up caches, memory protection, the fast
// on-chip memories (ITCM/DTCM), and to put the CPU to sleep until the next
// interrupt. Step 1-2 just remembers the values; Step 3 (memory map) and
// Step 5 (interrupts) give them real effects.
#pragma once

#include <cstdint>
#include <map>

namespace ds {

struct Cp15 {
    // c1 control register. Bit 13 = exception vectors at 0xFFFF0000 (the
    // DS BIOS lives there). Bits 16/18 = DTCM/ITCM enabled.
    uint32_t control = 0x00002078;
    bool halted = false;  // set by "wait for interrupt"; Step 5 wakes it up

    uint32_t read(uint32_t crn, uint32_t crm, uint32_t opc2) const;
    void write(uint32_t crn, uint32_t crm, uint32_t opc2, uint32_t value);

    uint32_t dtcm_setting() const { return read(9, 1, 0); }  // base + size
    uint32_t itcm_setting() const { return read(9, 1, 1); }

private:
    static uint32_t key(uint32_t crn, uint32_t crm, uint32_t opc2) {
        return (crn << 8) | (crm << 4) | opc2;
    }
    std::map<uint32_t, uint32_t> regs_;  // everything else, stored as written
};

}  // namespace ds
