// SPI: a simple serial bus where the CPU sends one byte and gets one byte
// back at the same time. The DS has two:
//
//   ARM7 SPI (0x040001C0)     three chips inside the DS:
//                               0 power management (backlights, power off)
//                               1 firmware flash   (user settings, Wi-Fi setup)
//                               2 touchscreen      (TSC2046: pen X/Y)
//   AUXSPI (0x040001A0)       the save chip on the game cartridge
//                             (EEPROM or flash - where Pokemon keeps its save)
//
// Each chip listens while it is "selected" (chip select). A transfer with
// the "hold" bit clear deselects it afterwards, which ends the command.
// Reference: GBATEK "DS Serial Peripheral Interface Bus (SPI)",
// "DS Touch Screen Controller", "DS Cartridge Backup".

#include "ds/nds.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ds {

namespace {

uint16_t crc16(const uint8_t* data, size_t n, uint16_t crc = 0xFFFF) {  // same as BIOS GetCRC16
    for (size_t i = 0; i < n; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) crc = (crc & 1) ? uint16_t((crc >> 1) ^ 0xA001) : uint16_t(crc >> 1);
    }
    return crc;
}

constexpr uint32_t FIRMWARE_SIZE = 256 * 1024;

// TSC2046 channels (control byte bits 4-6).
enum : uint8_t { TscTemp0 = 0, TscY = 1, TscBattery = 2, TscZ1 = 3, TscZ2 = 4, TscX = 5, TscMic = 6, TscTemp1 = 7 };

}  // namespace

// ===========================================================================
// ARM7 SPI bus
// ===========================================================================
// SPICNT bits: 0-1 speed, 7 busy (always done instantly here),
// 8-9 device, 10 16-bit mode (rarely used), 11 hold chip select,
// 14 interrupt when done, 15 bus on.
void Nds::spi_control_written() {
    if (!(spicnt_ & 0x8000)) spi_release();
}

void Nds::spi_data_written(uint8_t v) {
    if (!(spicnt_ & 0x8000)) return;
    const int dev = (spicnt_ >> 8) & 3;
    switch (dev) {
    case 0: spidata_ = power_transfer(v); break;
    case 1: spidata_ = firmware_transfer(v); break;
    case 2: spidata_ = touch_transfer(v); break;
    default: spidata_ = 0; break;
    }
    if (!(spicnt_ & 0x0800)) spi_release();   // hold bit clear: command over
    if (spicnt_ & 0x4000) raise_irq(1, IrqSpi);
}

void Nds::spi_release() {
    // A finished write or erase uses up the firmware's write enable.
    if (fw_.selected && (fw_.cmd == 0x0A || fw_.cmd == 0x02 || fw_.cmd == 0xDB || fw_.cmd == 0xD8))
        fw_write_enable_ = false;
    pm_.selected = fw_.selected = false;
    tsc_pos_ = 0;
}

// Power management chip: byte 1 = register number (bit 7 set = read),
// byte 2 = the value to write, or the value read back.
uint8_t Nds::power_transfer(uint8_t v) {
    if (!pm_.selected) { pm_.selected = true; pm_.cmd = v; pm_.count = 0; return 0; }
    if (++pm_.count != 1) return 0;
    uint8_t& reg = pm_regs_[pm_.cmd & 7];
    if (pm_.cmd & 0x80) return reg;
    reg = v;   // (bit 6 of register 0 would switch the DS off - ignored)
    return 0;
}

// Firmware flash (an ST M45PE20-style chip, 256 KB). Same commands as the
// cartridge flash: 03 read, 0B fast read, 05 status, 06/04 write enable
// on/off, 0A page write, 02 page program, DB page erase, D8 sector erase,
// 9F ID. Games do write to it (Pokemon Platinum does at boot): first 06,
// then they read the status and wait for the "write enabled" bit.
// Writes only change our in-memory copy; nothing is saved to disk.
uint8_t Nds::firmware_transfer(uint8_t v) {
    if (!fw_.selected) {
        fw_.selected = true; fw_.cmd = v; fw_.count = 0; fw_.addr = 0;
        if (v == 0x06) fw_write_enable_ = true;
        if (v == 0x04) fw_write_enable_ = false;
        return 0xFF;
    }
    fw_.count++;
    const uint8_t cmd = fw_.cmd;
    const bool addressed = cmd == 0x03 || cmd == 0x0B || cmd == 0x0A || cmd == 0x02 || cmd == 0xDB || cmd == 0xD8;
    if (addressed && fw_.count <= 3) {
        fw_.addr = (fw_.addr << 8) | v;
        if (fw_.count == 3) {
            fw_.page_pos = 0;
            if ((cmd == 0xDB || cmd == 0xD8) && fw_write_enable_) {   // erase: back to 0xFF
                const uint32_t len = cmd == 0xDB ? 256u : 0x10000u;
                std::fill_n(firmware_.begin() + std::ptrdiff_t(fw_.addr & (FIRMWARE_SIZE - 1) & ~(len - 1)), len, uint8_t(0xFF));
            }
        }
        return 0xFF;
    }
    switch (cmd) {
    case 0x0B:                                   // fast read: one dummy byte first
        if (fw_.count == 4) return 0xFF;
        [[fallthrough]];
    case 0x03:
        return firmware_[fw_.addr++ & (FIRMWARE_SIZE - 1)];
    case 0x05: return fw_write_enable_ ? 0x02 : 0x00;   // status: bit 1 = write enabled, never busy
    case 0x9F: { static constexpr uint8_t ID[3] = { 0x20, 0x40, 0x12 }; return fw_.count <= 3 ? ID[fw_.count - 1] : 0xFF; }
    case 0x0A: case 0x02: {                      // page write / program (wraps inside 256 bytes)
        if (!fw_write_enable_) return 0xFF;
        const uint32_t at = ((fw_.addr & ~0xFFu) | ((fw_.addr + fw_.page_pos++) & 0xFFu)) & (FIRMWARE_SIZE - 1);
        firmware_[at] = cmd == 0x02 ? uint8_t(firmware_[at] & v) : v;
        return 0xFF;
    }
    default: return 0xFF;
    }
}

// Touchscreen controller. A byte with bit 7 set is a command: "measure
// channel N". The 12-bit answer comes back over the next two bytes, high
// bits first: (value >> 5), then (value << 3).
uint8_t Nds::touch_transfer(uint8_t v) {
    uint8_t out = 0;
    if (tsc_pos_ == 1) out = uint8_t(tsc_result_ >> 5);
    else if (tsc_pos_ == 2) out = uint8_t(tsc_result_ << 3);
    if (v & 0x80) {
        switch ((v >> 4) & 7) {
        case TscX:   tsc_result_ = touch_down_ ? touch_x_ : 0; break;
        case TscY:   tsc_result_ = touch_down_ ? touch_y_ : 0xFFF; break;
        case TscZ1:  tsc_result_ = touch_down_ ? 0x200 : 0; break;   // pressure: "pressing"...
        case TscZ2:  tsc_result_ = touch_down_ ? 0xC00 : 0xFFF; break; // ...or "not"
        case TscMic: tsc_result_ = 0x800; break;                       // silence (halfway)
        default:     tsc_result_ = 0x800; break;                       // temperature / battery
        }
        if (v & 0x08) tsc_result_ &= 0xFF0;  // 8-bit mode: low bits are zero
        tsc_pos_ = 1;
    } else if (tsc_pos_) {
        tsc_pos_++;
    }
    return out;
}

// The front end tells us where the pen is, in bottom-screen pixels. The
// controller reports raw 12-bit readings; games turn them back into
// pixels with the calibration in the user settings (see load_rom: raw
// 0x200,0x200 = pixel 32,32 and raw 0xE00,0x800 = pixel 224,160).
void Nds::set_touch(bool down, int x, int y) {
    touch_down_ = down;
    if (!down) return;
    x = std::clamp(x, 0, SCREEN_W - 1);
    y = std::clamp(y, 0, SCREEN_H - 1);
    touch_x_ = uint16_t(std::clamp(0x200 + (x - 32) * 16, 0, 0xFFF));
    touch_y_ = uint16_t(std::clamp(0x200 + (y - 32) * 12, 0, 0xFFF));
}

// A firmware image with just what games look at: the header pointer to
// the user settings, a MAC address, and the two copies of the user
// settings (each with an update counter and a CRC; games use the valid
// copy with the higher counter).
void Nds::build_firmware(const uint8_t* user_settings) {
    firmware_.assign(FIRMWARE_SIZE, 0xFF);
    std::fill(firmware_.begin(), firmware_.begin() + 0x200, uint8_t(0));
    const uint32_t us_offset = FIRMWARE_SIZE - 0x200;              // 0x3FE00
    firmware_[0x20] = uint8_t((us_offset / 8) & 0xFF);             // in units of 8 bytes
    firmware_[0x21] = uint8_t((us_offset / 8) >> 8);
    firmware_[0x1D] = 0xFF;                                        // console type: original DS
    static constexpr uint8_t MAC[6] = { 0x00, 0x09, 0xBF, 0x12, 0x34, 0x56 };
    std::memcpy(&firmware_[0x36], MAC, sizeof MAC);
    for (uint32_t copy = 0; copy < 2; copy++) {
        uint8_t* p = &firmware_[us_offset + copy * 0x100];
        std::memcpy(p, user_settings, 0x70);
        p[0x70] = uint8_t(copy); p[0x71] = 0;                      // update counter
        uint16_t crc = crc16(p, 0x70);
        p[0x72] = uint8_t(crc); p[0x73] = uint8_t(crc >> 8);
    }
}

// ===========================================================================
// Cartridge save chip (AUXSPI)
// ===========================================================================
// AUXSPICNT bits: 0-1 speed, 6 hold chip select, 7 busy, 13 SPI mode
// (instead of ROM reads), 14 ROM-transfer interrupt, 15 slot on.
//
// Two families of chip, both using the usual SPI memory commands:
//   EEPROM: 06 write enable, 04 disable, 05 status, 03 read, 02 write
//           (address is 1, 2 or 3 bytes depending on size; the 512-byte one
//            puts address bit 8 in the command: 0B / 0A)
//   flash:  same, but 0A = page write, 02 = page program (can only clear
//           bits), DB = erase a page, D8 = erase a 64 KB sector, 9F = chip ID
// Pokemon HeartGold/SoulSilver and Black/White(2) carts also have an
// infrared chip (for the Pokewalker / C-Gear) in front of the flash: every
// command starts with one extra byte, 00 = "pass the rest to the flash".

namespace {

struct SaveInfo { uint32_t size, addr_bytes, page; bool flash; };
SaveInfo save_info(Nds::SaveType t) {
    switch (t) {
    case Nds::SaveType::Eeprom512:  return { 512, 1, 16, false };
    case Nds::SaveType::Eeprom8K:   return { 8 * 1024, 2, 32, false };
    case Nds::SaveType::Eeprom64K:  return { 64 * 1024, 2, 128, false };
    case Nds::SaveType::Eeprom128K: return { 128 * 1024, 3, 256, false };
    case Nds::SaveType::Flash256K:  return { 256 * 1024, 3, 256, true };
    case Nds::SaveType::Flash512K:  return { 512 * 1024, 3, 256, true };
    case Nds::SaveType::Flash1M:    return { 1024 * 1024, 3, 256, true };
    default:                        return { 0, 0, 0, false };
    }
}

// Save chips of games we know. Others get a guess (see choose_save_type).
// Key: the first 3 letters of the game code (the 4th is the region).
struct KnownSave { const char* code; Nds::SaveType type; };
constexpr KnownSave KNOWN_SAVES[] = {
    { "ADA", Nds::SaveType::Flash512K },  // Pokemon Diamond
    { "APA", Nds::SaveType::Flash512K },  // Pokemon Pearl
    { "CPU", Nds::SaveType::Flash512K },  // Pokemon Platinum
    { "IPK", Nds::SaveType::Flash512K },  // Pokemon HeartGold
    { "IPG", Nds::SaveType::Flash512K },  // Pokemon SoulSilver
    { "IRB", Nds::SaveType::Flash512K },  // Pokemon Black
    { "IRA", Nds::SaveType::Flash512K },  // Pokemon White
    { "IRE", Nds::SaveType::Flash512K },  // Pokemon Black 2
    { "IRD", Nds::SaveType::Flash512K },  // Pokemon White 2
};

}  // namespace

const char* Nds::save_type_name(SaveType t) {
    switch (t) {
    case SaveType::None:       return "none";
    case SaveType::Eeprom512:  return "EEPROM 512 bytes";
    case SaveType::Eeprom8K:   return "EEPROM 8 KB";
    case SaveType::Eeprom64K:  return "EEPROM 64 KB";
    case SaveType::Eeprom128K: return "EEPROM 128 KB";
    case SaveType::Flash256K:  return "flash 256 KB";
    case SaveType::Flash512K:  return "flash 512 KB";
    case SaveType::Flash1M:    return "flash 1 MB";
    }
    return "?";
}

void Nds::set_save_type(SaveType t) {
    save_.type = t;
    save_.data.assign(save_info(t).size, 0xFF);   // a blank chip reads all 0xFF
    save_.selected = save_.write_enable = save_.changed = false;
    save_.ir_pos = 0;
}

void Nds::choose_save_type() {
    const std::string& code = header.game_code;
    save_.infrared = !code.empty() && code[0] == 'I';
    for (const KnownSave& k : KNOWN_SAVES)
        if (code.compare(0, 3, k.code) == 0) { set_save_type(k.type); return; }
    // Unknown game: guess flash 512 KB (common for bigger games). A .sav
    // file from an earlier run (or another emulator) fixes this by its size.
    set_save_type(SaveType::Flash512K);
    save_guessed_ = true;
}

// A .sav file: plain save chip contents. The size tells us the chip type.
// (DeSmuME's .dsv files are the same plus a 122-byte footer.)
bool Nds::load_save(const std::vector<uint8_t>& file) {
    static constexpr char DSV_TAG[] = "|-DESMUME SAVE-|";
    size_t size = file.size();
    if (size > 122 && std::search(file.end() - 122, file.end(), DSV_TAG, DSV_TAG + 16) != file.end()) size -= 122;
    SaveType t;
    switch (size) {
    case 512:         t = SaveType::Eeprom512; break;
    case 8 * 1024:    t = SaveType::Eeprom8K; break;
    case 64 * 1024:   t = SaveType::Eeprom64K; break;
    case 128 * 1024:  t = SaveType::Eeprom128K; break;
    case 256 * 1024:  t = SaveType::Flash256K; break;
    case 512 * 1024:  t = SaveType::Flash512K; break;
    case 1024 * 1024: t = SaveType::Flash1M; break;
    default: return false;
    }
    set_save_type(t);
    std::copy(file.begin(), file.begin() + std::ptrdiff_t(size), save_.data.begin());
    save_guessed_ = false;
    return true;
}

void Nds::aux_control_written() {
    if ((auxspicnt_ & 0xA000) != 0xA000) save_release();   // left SPI mode: deselect
}

void Nds::aux_data_written(uint8_t v) {
    if ((auxspicnt_ & 0xA000) != 0xA000) return;           // slot off, or in ROM mode
    auxspidata_ = save_transfer(v);
    if (!(auxspicnt_ & 0x40)) save_release();
}

void Nds::save_release() {
    SaveChip& s = save_;
    if (s.selected) {
        // A finished write or erase turns write-enable back off (the chip's
        // safety catch: every write needs its own 06 first).
        if (s.cmd == 0x02 || s.cmd == 0x0A || s.cmd == 0xDB || s.cmd == 0xD8) s.write_enable = false;
    }
    s.selected = false;
    s.ir_pos = 0;
}

uint8_t Nds::save_transfer(uint8_t v) {
    SaveChip& s = save_;
    if (s.infrared) {   // the infrared chip's byte first
        if (s.ir_pos++ == 0) { s.ir_cmd = v; return 0; }
        if (s.ir_cmd == 0x08) return 0xAA;                 // "which IR chip?"
        if (s.ir_cmd != 0x00) return 0;                    // IR send/receive: no Pokewalker here
    }
    return save_chip_transfer(v);
}

uint8_t Nds::save_chip_transfer(uint8_t v) {
    SaveChip& s = save_;
    const SaveInfo info = save_info(s.type);
    if (info.size == 0) return 0xFF;

    if (!s.selected) {   // first byte: the command
        s.selected = true;
        s.cmd = v; s.count = 0; s.addr = 0; s.page_pos = 0;
        if (s.type == SaveType::Eeprom512 && ((v & 0xF7) == 0x02 || (v & 0xF7) == 0x03)) {
            s.addr = (v >> 3) & 1;   // command bit 3 = address bit 8
            s.cmd = v & 0xF7;
        }
        if (s.cmd == 0x06) s.write_enable = true;
        if (s.cmd == 0x04) s.write_enable = false;
        return 0xFF;
    }

    s.count++;
    const uint32_t mask = info.size - 1;
    const bool in_address = s.count <= info.addr_bytes;
    if (in_address && (s.cmd == 0x02 || s.cmd == 0x03 || s.cmd == 0x0A || s.cmd == 0x0B ||
                       s.cmd == 0xDB || s.cmd == 0xD8)) {
        s.addr = (s.addr << 8) | v;
        if (s.count == info.addr_bytes && info.flash && (s.cmd == 0xDB || s.cmd == 0xD8) && s.write_enable) {
            const uint32_t len = s.cmd == 0xDB ? 256u : 0x10000u;   // erase: back to 0xFF
            std::fill_n(s.data.begin() + std::ptrdiff_t(s.addr & mask & ~(len - 1)), len, uint8_t(0xFF));
            s.changed = true;
        }
        return 0xFF;
    }

    switch (s.cmd) {
    case 0x05: return s.write_enable ? 0x02 : 0x00;        // status: bit 1 = write enabled
    case 0x9F: {                                           // flash chip ID: maker, type, size
        if (!info.flash) return 0xFF;
        const uint8_t id[3] = { 0x20, 0x40, uint8_t(info.size == 256 * 1024 ? 0x12 : info.size == 512 * 1024 ? 0x13 : 0x14) };
        return s.count <= 3 ? id[s.count - 1] : 0xFF;
    }
    case 0x0B:                                             // flash "fast read": one dummy byte first
        if (!info.flash) return 0xFF;
        if (s.count == info.addr_bytes + 1) return 0xFF;
        [[fallthrough]];
    case 0x03:                                             // read: one byte per transfer
        return s.data[s.addr++ & mask];
    case 0x0A:                                             // flash page write
        if (!info.flash) return 0xFF;
        [[fallthrough]];
    case 0x02: {                                           // write (wraps inside one page)
        if (!s.write_enable) return 0xFF;
        const uint32_t page = info.page;
        const uint32_t at = ((s.addr & ~(page - 1)) | ((s.addr + s.page_pos++) & (page - 1))) & mask;
        if (info.flash && s.cmd == 0x02) s.data[at] &= v;  // program: bits can only go 1 -> 0
        else s.data[at] = v;
        s.changed = true;
        return 0xFF;
    }
    default: return 0xFF;                                  // 01 write status, B9/AB power: nothing to do
    }
}

}  // namespace ds
