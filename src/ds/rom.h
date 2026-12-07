// The .nds file header: the first 512 bytes of every DS game. It says where
// in the file the ARM9 and ARM7 programs are, where in RAM they go, and
// where each CPU starts running. (See GBATEK "DS Cartridge Header".)
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace ds {

struct CpuBinary {
    uint32_t rom_offset = 0;  // where the code is in the .nds file
    uint32_t entry = 0;       // where the CPU starts executing
    uint32_t ram_address = 0; // where the code is copied to
    uint32_t size = 0;
};

struct RomHeader {
    std::string title;      // 12 chars, e.g. "POKEMON D"
    std::string game_code;  // 4 chars, e.g. "ADAE"
    CpuBinary arm9, arm7;
    uint16_t header_crc = 0;
};

// Fills `out` from the file. Returns "" on success, or what's wrong.
std::string parse_rom_header(const std::vector<uint8_t>& rom, RomHeader& out);

}  // namespace ds
