// The CPU's view of memory. The CPU doesn't know what's at an address - RAM,
// the cartridge, a graphics register - it just asks the bus. Step 3 builds
// the real DS memory map behind this; tests use a simple flat block of RAM.
#pragma once

#include <cstdint>

namespace ds {

class Bus {
public:
    virtual ~Bus() = default;
    virtual uint8_t  read8(uint32_t addr) = 0;
    virtual uint16_t read16(uint32_t addr) = 0;
    virtual uint32_t read32(uint32_t addr) = 0;
    virtual void write8(uint32_t addr, uint8_t value) = 0;
    virtual void write16(uint32_t addr, uint16_t value) = 0;
    virtual void write32(uint32_t addr, uint32_t value) = 0;
};

}  // namespace ds
