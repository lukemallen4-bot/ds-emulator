# Builds tools/homebrew/hello.nds from hello/ with LLVM (clang, ld.lld,
# llvm-objcopy) - no devkitPro needed. Run from the repo root:
#     python tools/homebrew/build.py
import os, struct, subprocess, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.join(HERE, "hello")
ARM9_ADDR, ARM7_ADDR = 0x02000000, 0x03800000

def build(cpu, march, origin, sources, tmp):
    objs = []
    for s in sources:
        o = os.path.join(tmp, f"{cpu}_{os.path.basename(s)}.o")
        cmd = ["clang", f"--target={march}-none-eabi", "-c", os.path.join(SRC, s), "-o", o]
        if s.endswith(".c"):  # C code is compiled to Thumb, like most DS games
            cmd += ["-mthumb", "-O2", "-ffreestanding", "-fno-builtin", "-Wall", "-Wextra"]
        subprocess.run(cmd, check=True)
        objs.append(o)
    elf, binf = os.path.join(tmp, cpu + ".elf"), os.path.join(tmp, cpu + ".bin")
    subprocess.run(["ld.lld", "-T", os.path.join(SRC, "link.ld"), f"--defsym=LOAD_ADDR={origin:#x}",
                    *objs, "-o", elf], check=True)
    subprocess.run(["llvm-objcopy", "-O", "binary", elf, binf], check=True)
    data = open(binf, "rb").read()
    return data + b"\0" * (-len(data) % 4)

def crc16(data):  # CRC-16/MODBUS, as used by the DS header
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc

with tempfile.TemporaryDirectory() as tmp:
    arm9 = build("arm9", "armv5te", ARM9_ADDR, ["crt0_arm9.s", "arm9.c"], tmp)
    arm7 = build("arm7", "armv4t", ARM7_ADDR, ["crt0_arm7.s", "arm7.c"], tmp)

arm9_off = 0x200
arm7_off = (arm9_off + len(arm9) + 0x1FF) & ~0x1FF
total = arm7_off + len(arm7)

h = bytearray(0x200)
h[0x000:0x00C] = b"HELLO DS".ljust(12, b"\0")   # title
h[0x00C:0x010] = b"HELO"                         # game code
h[0x010:0x012] = b"00"                           # maker code
struct.pack_into("<IIII", h, 0x020, arm9_off, ARM9_ADDR, ARM9_ADDR, len(arm9))
struct.pack_into("<IIII", h, 0x030, arm7_off, ARM7_ADDR, ARM7_ADDR, len(arm7))
struct.pack_into("<II", h, 0x080, total, 0x4000)  # used ROM size, header size
# (A real cartridge also needs the Nintendo logo at 0x0C0 for the BIOS check;
#  direct boot skips that check, so it's left out.)
struct.pack_into("<H", h, 0x15E, crc16(h[:0x15E]))

rom = bytearray(total)
rom[:0x200] = h
rom[arm9_off:arm9_off + len(arm9)] = arm9
rom[arm7_off:arm7_off + len(arm7)] = arm7
out = os.path.join(HERE, "hello.nds")
open(out, "wb").write(rom)
print(f"wrote {out}: {len(rom)} bytes (ARM9 {len(arm9)}, ARM7 {len(arm7)})")
