#include "ds/rom.h"

namespace ds {

namespace {
uint32_t u32(const std::vector<uint8_t>& d, size_t at) {
    return d[at] | (d[at + 1] << 8) | (d[at + 2] << 16) | (uint32_t(d[at + 3]) << 24);
}
std::string text(const std::vector<uint8_t>& d, size_t at, size_t len) {
    std::string s;
    for (size_t i = 0; i < len && d[at + i] != 0; i++)
        s += (d[at + i] >= 32 && d[at + i] < 127) ? char(d[at + i]) : '?';
    return s;
}
CpuBinary binary(const std::vector<uint8_t>& d, size_t at) {
    return { u32(d, at), u32(d, at + 4), u32(d, at + 8), u32(d, at + 12) };
}
}  // namespace

std::string parse_rom_header(const std::vector<uint8_t>& rom, RomHeader& out) {
    if (rom.size() < 0x200) return "file is too small to be a DS ROM";
    out.title = text(rom, 0x000, 12);
    out.game_code = text(rom, 0x00C, 4);
    out.arm9 = binary(rom, 0x020);
    out.arm7 = binary(rom, 0x030);
    out.header_crc = uint16_t(rom[0x15E] | (rom[0x15F] << 8));

    // Sanity checks, so a bad file gives a clear message instead of a crash.
    for (const CpuBinary* b : { &out.arm9, &out.arm7 }) {
        const char* which = (b == &out.arm9) ? "ARM9" : "ARM7";
        if (uint64_t(b->rom_offset) + b->size > rom.size())
            return std::string(which) + " code runs past the end of the file";
        if (b->size > 4 * 1024 * 1024)
            return std::string(which) + " code is bigger than the DS's RAM";
    }
    return "";
}

}  // namespace ds
