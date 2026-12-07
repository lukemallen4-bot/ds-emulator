// ARM load/store instructions: LDR/STR, LDRH/STRH/LDRSB/LDRSH/LDRD/STRD,
// LDM/STM (incl. PUSH/POP), SWP.
//
// This is where the ARM7 and ARM9 differ the most, mostly in what happens
// with odd edge cases. Real games (and the BIOS) do hit some of them.

#include "cpu/arm_cpu.h"
#include "cpu/arm_alu.h"
#include <bit>

namespace ds {

using namespace alu;

// Reading a 32-bit word from an address that isn't a multiple of 4: both
// CPUs read the aligned word and ROTATE it so the addressed byte ends up at
// the bottom. (Old GBA/DS code sometimes relies on this.)
uint32_t ArmCpu::load32_rotated(uint32_t addr) {
    uint32_t value = bus->read32(addr & ~3u);
    return std::rotr(value, static_cast<int>((addr & 3) * 8));
}

// Unsigned halfword. Odd address: the ARM7 rotates like above; the ARM9
// simply ignores bit 0.
uint32_t ArmCpu::load16(uint32_t addr) {
    uint32_t value = bus->read16(addr & ~1u);
    if (arch_ == ArmArch::ARMv4T && (addr & 1)) value = std::rotr(value, 8);
    return value;
}

// Signed halfword. Odd address on the ARM7 turns into a signed BYTE load.
uint32_t ArmCpu::load16_signed(uint32_t addr) {
    if (arch_ == ArmArch::ARMv4T && (addr & 1))
        return static_cast<uint32_t>(static_cast<int8_t>(bus->read8(addr)));
    return static_cast<uint32_t>(static_cast<int16_t>(bus->read16(addr & ~1u)));
}

// Loading into the PC is a jump. On the ARM9, bit 0 of the loaded value
// also picks ARM/Thumb (so "POP {pc}" can return into Thumb code).
void ArmCpu::load_pc(uint32_t value) {
    if (arch_ == ArmArch::ARMv5TE) set_flag(psr::T, bit(value, 0));
    write_pc(value);
}

// ---------------------------------------------------------------------------
// LDR / STR / LDRB / STRB
//   cond 01 I P U B W L Rn Rd offset
//   I: offset is a (shifted) register instead of a 12-bit number
//   P: add offset before (pre) or after (post) the access
//   U: add (1) or subtract (0) the offset      B: byte instead of word
//   W: write the new address back into Rn      L: load (1) or store (0)
// ---------------------------------------------------------------------------
void ArmCpu::exec_single_transfer(uint32_t op) {
    const bool reg_offset = bit(op, 25), pre = bit(op, 24), up = bit(op, 23);
    const bool byte = bit(op, 22), wb = bit(op, 21), load = bit(op, 20);
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF;

    uint32_t offset;
    if (reg_offset) {
        bool unused_carry = c();
        offset = shift_by_immediate((op >> 5) & 3, r[op & 0xF], (op >> 7) & 0x1F, unused_carry);
    } else {
        offset = op & 0xFFF;
    }

    const uint32_t base = r[rn];
    const uint32_t moved = up ? base + offset : base - offset;
    const uint32_t addr = pre ? moved : base;
    const bool writeback = !pre || wb;  // post-indexed always writes back

    if (load) {
        uint32_t value = byte ? bus->read8(addr) : load32_rotated(addr);
        if (writeback) r[rn] = moved;   // first, so "LDR r0, [r0], #4" keeps the loaded value
        if (rd == 15) load_pc(value);
        else r[rd] = value;
    } else {
        uint32_t value = (rd == 15) ? r[15] + 4 : r[rd];  // storing PC gives address + 12
        if (byte) bus->write8(addr, static_cast<uint8_t>(value));
        else bus->write32(addr & ~3u, value);
        if (writeback) r[rn] = moved;
    }
}

// ---------------------------------------------------------------------------
// LDRH / STRH / LDRSB / LDRSH, and (ARM9) LDRD / STRD
//   cond 000 P U I W L Rn Rd offset_hi 1 S H 1 offset_lo
//   I here means "immediate" (8-bit offset split in two nibbles).
// ---------------------------------------------------------------------------
void ArmCpu::exec_halfword_transfer(uint32_t op) {
    const bool pre = bit(op, 24), up = bit(op, 23), imm = bit(op, 22);
    const bool wb = bit(op, 21), load = bit(op, 20);
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF;
    const uint32_t sh = (op >> 5) & 3;  // 1 = H, 2 = SB / LDRD, 3 = SH / STRD

    const uint32_t offset = imm ? (((op >> 4) & 0xF0) | (op & 0xF)) : r[op & 0xF];
    const uint32_t base = r[rn];
    const uint32_t moved = up ? base + offset : base - offset;
    const uint32_t addr = pre ? moved : base;
    const bool writeback = !pre || wb;

    if (load) {
        uint32_t value = (sh == 1) ? load16(addr)                                   // LDRH
                       : (sh == 2) ? static_cast<uint32_t>(static_cast<int8_t>(bus->read8(addr)))  // LDRSB
                                   : load16_signed(addr);                           // LDRSH
        if (writeback) r[rn] = moved;
        if (rd == 15) load_pc(value);
        else r[rd] = value;
        return;
    }

    if (sh == 1) {  // STRH
        uint32_t value = (rd == 15) ? r[15] + 4 : r[rd];
        bus->write16(addr & ~1u, static_cast<uint16_t>(value));
        if (writeback) r[rn] = moved;
        return;
    }

    // LDRD / STRD: two registers (Rd, Rd+1) at once. ARM9 only.
    if (arch_ == ArmArch::ARMv4T || rd == 15) {
        enter_exception(Mode::Undefined, 0x04);
        return;
    }
    if (sh == 2) {  // LDRD
        uint32_t lo = bus->read32(addr & ~3u), hi = bus->read32((addr + 4) & ~3u);
        if (writeback) r[rn] = moved;
        r[rd] = lo;
        r[rd + 1] = hi;
    } else {        // STRD
        bus->write32(addr & ~3u, r[rd]);
        bus->write32((addr + 4) & ~3u, rd + 1 == 15 ? r[15] + 4 : r[rd + 1]);
        if (writeback) r[rn] = moved;
    }
}

// ---------------------------------------------------------------------------
// LDM / STM - load or store many registers at once (PUSH/POP are these).
//   cond 100 P U S W L Rn register_list(16 bits, one per register)
// Registers always go lowest-numbered at the lowest address, whichever
// direction the stack grows.
// ---------------------------------------------------------------------------
void ArmCpu::exec_block_transfer(uint32_t op) {
    const bool pre = bit(op, 24), up = bit(op, 23), s_bit = bit(op, 22);
    const bool wb = bit(op, 21), load = bit(op, 20);
    const uint32_t rn = (op >> 16) & 0xF;
    uint32_t list = op & 0xFFFF;

    // Empty list: the base still moves by 0x40 (as if 16 registers). The ARM7
    // also transfers the PC; the ARM9 transfers nothing.
    const bool empty = (list == 0);
    if (empty && arch_ == ArmArch::ARMv4T) list = 1u << 15;
    const uint32_t bytes = empty ? 0x40 : static_cast<uint32_t>(std::popcount(list)) * 4;

    const uint32_t base = r[rn];
    uint32_t addr = up ? base : base - bytes;   // lowest address touched...
    if (pre == up) addr += 4;                   // ...adjusted for IB / DA
    const uint32_t new_base = up ? base + bytes : base - bytes;

    // S bit ("^"): with PC in an LDM list it means "return from exception";
    // otherwise it means "use the User-mode registers" (for task switching).
    const bool pc_in_list = bit(list, 15);
    const bool user_bank = s_bit && !(load && pc_in_list);
    const uint32_t saved_cpsr = cpsr_;
    if (user_bank) set_cpsr((cpsr_ & ~psr::MODE_MASK) | static_cast<uint32_t>(Mode::User));

    const uint32_t lowest = static_cast<uint32_t>(std::countr_zero(list));

    if (load) {
        uint32_t pc_value = 0;
        for (uint32_t i = 0; i < 16; i++) {
            if (!bit(list, i)) continue;
            uint32_t value = bus->read32(addr & ~3u);
            if (i == 15) pc_value = value;
            else r[i] = value;
            addr += 4;
        }
        if (user_bank) set_cpsr(saved_cpsr);

        if (wb) {
            // Base register also in the list: which wins, the loaded value
            // or the written-back address?
            //   ARM7: always the loaded value.
            //   ARM9: the written-back address, unless Rn is the LAST
            //         register in the list (and not the only one).
            bool in_list = bit(list, rn);
            bool only = (list == (1u << rn));
            bool last = (list >> rn) == 1;
            if (!in_list || (arch_ == ArmArch::ARMv5TE && (only || !last)))
                r[rn] = new_base;
        }
        if (pc_in_list) {
            if (s_bit) {        // LDM sp!, {..., pc}^ : exception return
                set_cpsr(spsr());
                write_pc(pc_value);
            } else {
                load_pc(pc_value);
            }
        }
    } else {
        for (uint32_t i = 0; i < 16; i++) {
            if (!bit(list, i)) continue;
            uint32_t value = (i == 15) ? r[15] + 4 : r[i];
            // Storing the base register while writing it back: the ARM7
            // stores the NEW base unless Rn is the first register stored.
            // The ARM9 always stores the old base.
            if (i == rn && wb && arch_ == ArmArch::ARMv4T && i != lowest) value = new_base;
            bus->write32(addr & ~3u, value);
            addr += 4;
        }
        if (user_bank) set_cpsr(saved_cpsr);
        if (wb) r[rn] = new_base;
    }
}

// SWP / SWPB: read memory into Rd and write Rm there, as one step that
// nothing else can interrupt (used for locks between the two CPUs).
void ArmCpu::exec_swap(uint32_t op) {
    const uint32_t rn = (op >> 16) & 0xF, rd = (op >> 12) & 0xF, rm = op & 0xF;
    const uint32_t addr = r[rn];
    const uint32_t source = r[rm];  // read before Rd is overwritten (Rd may equal Rm)
    if (bit(op, 22)) {
        uint32_t old = bus->read8(addr);
        bus->write8(addr, static_cast<uint8_t>(source));
        r[rd] = old;
    } else {
        uint32_t old = load32_rotated(addr);
        bus->write32(addr & ~3u, source);
        r[rd] = old;
    }
}

}  // namespace ds
