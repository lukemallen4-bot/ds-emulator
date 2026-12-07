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
    // (Change it with write(), not directly, so the cached limits below update.)
    uint32_t control = 0x00002078;
    bool halted = false;  // set by "wait for interrupt"; the CPU moves it to ArmCpu::halted

    uint32_t read(uint32_t crn, uint32_t crm, uint32_t opc2) const;
    void write(uint32_t crn, uint32_t crm, uint32_t opc2, uint32_t value);

    // Tightly-coupled memory: fast RAM inside the ARM9. Each region register
    // holds a base address (bits 31-12) and a size code: 512 bytes << n.
    // The DS has 16 KB of DTCM (data) and 32 KB of ITCM (code + data);
    // a bigger "virtual" size just repeats (mirrors) the real memory.
    uint32_t dtcm_region = 0;  // c9,c1,0
    uint32_t itcm_region = 0;  // c9,c1,1  (base is always 0 on the DS)

    // Checked on EVERY ARM9 memory access, so they're worked out once when
    // the registers change instead of each time. 0 = switched off.
    uint32_t itcm_limit = 0;   // ITCM covers [0, itcm_limit)
    uint32_t dtcm_base = 0;    // DTCM covers [dtcm_base, dtcm_base + dtcm_limit)
    uint32_t dtcm_limit = 0;

private:
    void update_tcm();
    static uint32_t region_size(uint32_t reg) {
        uint32_t n = (reg >> 1) & 0x1F;
        return n >= 23 ? 0xFFFFFFFFu : (512u << n);  // cap: 512 << 23 = 4 GB
    }
    static uint32_t key(uint32_t crn, uint32_t crm, uint32_t opc2) {
        return (crn << 8) | (crm << 4) | opc2;
    }
    std::map<uint32_t, uint32_t> regs_;  // everything else, stored as written
};

}  // namespace ds
