// A "where is it stuck?" report. When a game hangs without crashing, the
// CPUs are usually going round a small loop waiting for something - a
// register bit, an interrupt, a reply from the other CPU. This shows:
//   - where each CPU is, and the code around it (raw words: disassemble
//     them with any ARM disassembler)
//   - the addresses it spent the last few thousand slices at
//   - the last I/O registers it read, and what it got back
//   - the main display / interrupt registers

#include "ds/nds.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <vector>

namespace ds {

std::string Nds::debug_report() {
    std::string out;
    char buf[256];
#define add(...) do { std::snprintf(buf, sizeof buf, __VA_ARGS__); out += buf; } while (0)

    add("==== debug report: frame %llu ====\n", static_cast<unsigned long long>(frame_count));
    if (!secure_area_note_.empty()) add("%s\n", secure_area_note_.c_str());
    if (!stop_reason.empty()) add("STOPPED: %s\n", stop_reason.c_str());
    add("DISPCNT A=%08X B=%08X  POWCNT1=%04X  VRAMCNT=%02X %02X %02X %02X %02X %02X %02X %02X %02X\n",
        eng_[0].dispcnt(), eng_[1].dispcnt(), powcnt1_, vramcnt_[0], vramcnt_[1], vramcnt_[2], vramcnt_[3],
        vramcnt_[4], vramcnt_[5], vramcnt_[6], vramcnt_[7], vramcnt_[8]);
    add("EXMEMCNT=%04X ROMCTRL=%08X AUXSPICNT=%04X  cart cmd %02X, %zu/%zu bytes read\n",
        exmemcnt_, romctrl_, auxspicnt_, cart_cmd_[0], cart_pos_, cart_data_.size());

    for (int c = 0; c < 2; c++) {
        ArmCpu& p = cpu(c);
        const CpuHw& h = hw_[size_t(c)];
        const bool thumb = p.thumb();
        const uint32_t pc = p.r[15];
        add("\n--- %s: PC=%08X %s mode=%02X%s%s  IME=%u IE=%08X IF=%08X\n", c == 0 ? "ARM9" : "ARM7", pc,
            thumb ? "Thumb" : "ARM", p.cpsr() & 0x1F, p.halted ? " HALTED" : "",
            intr_waiting_[c] ? " (in IntrWait)" : "", h.ime, h.ie, h.iflags);
        add("    r0-r7:  %08X %08X %08X %08X %08X %08X %08X %08X\n", p.r[0], p.r[1], p.r[2], p.r[3], p.r[4], p.r[5], p.r[6], p.r[7]);
        add("    r8-r15: %08X %08X %08X %08X %08X %08X %08X %08X\n", p.r[8], p.r[9], p.r[10], p.r[11], p.r[12], p.r[13], p.r[14], p.r[15]);

        // Code around the PC.
        const uint32_t step = thumb ? 2 : 4;
        const uint32_t start = (pc & ~(step - 1)) - 8 * step;
        add("    code from %08X:", start);
        for (uint32_t i = 0; i < 16; i++) {
            const uint32_t a = start + i * step;
            if (thumb) add(" %04X", c == 0 ? read9<uint16_t>(a) : read7<uint16_t>(a));
            else add(" %08X", c == 0 ? read9<uint32_t>(a) : read7<uint32_t>(a));
        }
        out += "\n";

        // Where it has spent its time lately (most visited first).
        std::map<uint32_t, int> visits;
        const uint32_t n = std::min<uint32_t>(pc_sample_pos_, 4096);
        for (uint32_t i = 0; i < n; i++) visits[pc_samples_[size_t(c)][i]]++;
        std::vector<std::pair<int, uint32_t>> hot;
        for (auto [addr, count] : visits) hot.push_back({ count, addr });
        std::sort(hot.rbegin(), hot.rend());
        add("    hot spots (of %u samples):", n);
        for (size_t i = 0; i < hot.size() && i < 8; i++) add(" %08X x%d", hot[i].second, hot[i].first);
        out += "\n";

        // Last IPC FIFO words this CPU sent. NitroSDK games use bits 0-4 as a
        // "tag" (who the message is for), bit 5 = error, bits 6-31 = data.
        static const char* TAGS[] = { "EX", "USER0", "USER1", "SYSTEM", "NVRAM", "RTC", "TOUCH", "SOUND",
                                      "PM", "MIC", "WM", "FS", "OS", "CTRDG", "CARD" };
        add("    last FIFO words sent:");
        const uint32_t fpos = fifo_trace_pos_[size_t(c)];
        for (uint32_t i = 0; i < 16; i++) {
            if (fpos < 16 && i < 16 - fpos) continue;
            const uint32_t w = fifo_trace_[size_t(c)][(fpos + i) & 15];
            const uint32_t tag = w & 31;
            add("%s%08X(%s %X)", (i % 4 == 0) ? "\n      " : "  ", w, tag < 15 ? TAGS[tag] : "tag", w >> 6);
        }
        out += "\n";

        // Last I/O reads, oldest first.
        add("    last I/O reads:");
        const uint32_t pos = io_trace_pos_[size_t(c)];
        for (uint32_t i = 0; i < 32; i++) {
            if (pos < 32 && i < 32 - pos) continue;   // not filled yet
            const IoRead& r = io_trace_[size_t(c)][(pos + i) & 31];
            add("%s%08X=%X", (i % 6 == 0) ? "\n      " : "  ", r.addr, r.value);
        }
        out += "\n";
    }
    return out;
#undef add
}

}  // namespace ds
