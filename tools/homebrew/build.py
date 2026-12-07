# Builds our homebrew test ROMs with LLVM (clang, ld.lld, llvm-objcopy) -
# no devkitPro needed. Run from the repo root:
#     python tools/homebrew/build.py
#   hello.nds    - the D-pad square demo (Step 3a)
#   systest.nds  - checks interrupts, timers, DMA, IPC, cartridge, BIOS calls (Step 3b)
#   gfxtest.nds  - a fixed scene for checking the 2D graphics engines (Step 4a)
#   fxtest.nds   - windows, blending, mosaic, special sprites, touchscreen, save chip (Step 4b)
#   synctest.nds - the IPCSYNC start-up handshake NitroSDK games do (needs WaitByLoop to take time)
import os, struct, subprocess, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ARM9_ADDR, ARM7_ADDR = 0x02000000, 0x03800000

def build_cpu(src_dir, cpu, march, origin, tmp):
    objs = []
    for s in (f"crt0_{cpu}.s", f"{cpu}.c"):
        o = os.path.join(tmp, f"{cpu}_{s}.o")
        cmd = ["clang", f"--target={march}-none-eabi", "-c", os.path.join(src_dir, s), "-o", o]
        if s.endswith(".c"):  # C code is compiled to Thumb, like most DS games
            cmd += ["-mthumb", "-O2", "-ffreestanding", "-fno-builtin", "-Wall", "-Wextra", "-I", src_dir]
        subprocess.run(cmd, check=True)
        objs.append(o)
    elf, binf = os.path.join(tmp, cpu + ".elf"), os.path.join(tmp, cpu + ".bin")
    subprocess.run(["ld.lld", "-T", os.path.join(src_dir, "link.ld"), f"--defsym=LOAD_ADDR={origin:#x}",
                    *objs, "-o", elf], check=True)
    subprocess.run(["llvm-objcopy", "-O", "binary", elf, binf], check=True)
    data = open(binf, "rb").read()
    return data + b"\0" * (-len(data) % 4)

def crc16(data):  # CRC-16/MODBUS, as used by the DS header (and BIOS GetCRC16)
    crc = 0xFFFF
    for b in data:
        crc ^= b
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return crc

def make_rom(name, title, code, extra=None):
    src = os.path.join(HERE, name)
    with tempfile.TemporaryDirectory() as tmp:
        arm9 = build_cpu(src, "arm9", "armv5te", ARM9_ADDR, tmp)
        arm7 = build_cpu(src, "arm7", "armv4t", ARM7_ADDR, tmp)
    arm9_off = 0x200
    arm7_off = (arm9_off + len(arm9) + 0x1FF) & ~0x1FF
    total = arm7_off + len(arm7)
    if extra:
        assert total <= extra[0], "code overlaps the extra data"
        total = extra[0] + len(extra[1])
    h = bytearray(0x200)
    h[0x000:0x00C] = title.encode().ljust(12, b"\0")
    h[0x00C:0x010] = code.encode()
    h[0x010:0x012] = b"00"
    struct.pack_into("<IIII", h, 0x020, arm9_off, ARM9_ADDR, ARM9_ADDR, len(arm9))
    struct.pack_into("<IIII", h, 0x030, arm7_off, ARM7_ADDR, ARM7_ADDR, len(arm7))
    struct.pack_into("<II", h, 0x080, total, 0x4000)
    # (A real cartridge also needs the Nintendo logo at 0x0C0 for the BIOS
    #  check; direct boot skips that check, so it's left out.)
    struct.pack_into("<H", h, 0x15E, crc16(h[:0x15E]))
    rom = bytearray(total)
    rom[:0x200] = h
    rom[arm9_off:arm9_off + len(arm9)] = arm9
    rom[arm7_off:arm7_off + len(arm7)] = arm7
    if extra: rom[extra[0]:extra[0] + len(extra[1])] = extra[1]
    out = os.path.join(HERE, name + ".nds")
    open(out, "wb").write(rom)
    print(f"wrote {os.path.relpath(out)}: {len(rom)} bytes (ARM9 {len(arm9)}, ARM7 {len(arm7)})")

# ---------------------------------------------------------------------------
# Compressors in the DS BIOS formats, so systest can check the BIOS's
# decompressors against data we know.
# ---------------------------------------------------------------------------
def lz77(data):
    out = bytearray(struct.pack("<I", 0x10 | (len(data) << 8)))
    i = 0
    while i < len(data):
        flag_at = len(out); out.append(0); flags = 0
        for bit in range(8):
            if i >= len(data): break
            best_len, best_back = 0, 0
            for back in range(1, min(i, 4096) + 1):
                n = 0
                while n < 18 and i + n < len(data) and data[i + n] == data[i - back + n]: n += 1
                if n > best_len: best_len, best_back = n, back
            if best_len >= 3:
                flags |= 0x80 >> bit
                out += bytes([((best_len - 3) << 4) | ((best_back - 1) >> 8), (best_back - 1) & 0xFF])
                i += best_len
            else:
                out.append(data[i]); i += 1
        out[flag_at] = flags
    return bytes(out + b"\0" * (-len(out) % 4))

def run_length(data):
    out = bytearray(struct.pack("<I", 0x30 | (len(data) << 8)))
    i = 0
    while i < len(data):
        run = 1
        while i + run < len(data) and run < 130 and data[i + run] == data[i]: run += 1
        if run >= 3:
            out += bytes([0x80 | (run - 3), data[i]]); i += run
        else:
            j = i
            while j < len(data) and j - i < 128:
                if j + 2 < len(data) and data[j] == data[j + 1] == data[j + 2]: break
                j += 1
            out.append(j - i - 1); out += data[i:j]; i = j
    return bytes(out + b"\0" * (-len(out) % 4))

def huffman(data):  # 8-bit Huffman, DS/GBA tree layout
    import heapq, itertools
    counts = {}
    for b in data: counts[b] = counts.get(b, 0) + 1
    tick = itertools.count()
    heap = [(n, next(tick), b) for b, n in counts.items()]
    heapq.heapify(heap)
    while len(heap) > 1:
        a, b = heapq.heappop(heap), heapq.heappop(heap)
        heapq.heappush(heap, (a[0] + b[0], next(tick), (a[2], b[2])))
    root = heap[0][2]
    # Lay the tree out breadth-first: each internal node's two children sit
    # side by side at an even position, which the node points to.
    table = {1: None}; codes = {}
    queue = [(root, 1, "")]; next_free = 2
    while queue:
        node, pos, path = queue.pop(0)
        if not isinstance(node, tuple):  # a single-symbol tree
            node = (node, node)
        child_pos = next_free; next_free += 2
        offset = (child_pos - (pos & ~1) - 2) // 2
        assert offset < 64, "tree too wide for this simple layout"
        byte = offset
        for k, child in enumerate(node):
            if isinstance(child, tuple):
                queue.append((child, child_pos + k, path + str(k)))
            else:
                byte |= 0x80 >> k  # bit 7: child 0 is data, bit 6: child 1 is data
                table[child_pos + k] = child; codes[child] = path + str(k)
        table[pos] = byte
    size = (next_free + 3) & ~3
    tree = bytearray(size)
    for p, v in table.items(): tree[p] = v
    tree[0] = size // 2 - 1
    bits = "".join(codes[b] for b in data)
    bits += "0" * (-len(bits) % 32)
    stream = b"".join(struct.pack("<I", int(bits[i:i + 32], 2)) for i in range(0, len(bits), 32))
    return struct.pack("<I", 0x28 | (len(data) << 8)) + bytes(tree) + stream

def c_array(name, data):
    data = data + b"\0" * (-len(data) % 4)
    rows = ",\n    ".join(", ".join(f"0x{b:02X}" for b in data[i:i + 16]) for i in range(0, len(data), 16))
    return f"static const uint8_t {name}[] __attribute__((aligned(4))) = {{\n    {rows}\n}};\n"

def systest_data():
    # 1 KB of test data using 16 different byte values, with repeats and
    # runs so all three compressors have something to do.
    data = bytearray()
    k = 0
    while len(data) < 1024:
        sym = 0x40 + (k * 7) % 16
        data += bytes([sym]) * (1 + (k * 5) % 6)
        if k % 9 == 0: data += b"HELLO DS"[: (k % 8) + 1].translate(bytes.maketrans(b"HELODS ", b"@ABCDEF"))
        k += 1
    data = bytes(data[:1024])
    lz, rl, hf = lz77(data), run_length(data), huffman(data)
    open(os.path.join(HERE, "systest", "testdata.h"), "w").write(
        "// Generated by tools/homebrew/build.py - don't edit.\n#pragma once\n#include <stdint.h>\n"
        f"#define ORIGINAL_SIZE {len(data)}u\n" + c_array("ORIGINAL", data) + c_array("LZ77_DATA", lz) +
        c_array("RL_DATA", rl) + c_array("HUFF_DATA", hf))
    print(f"testdata: {len(data)} bytes -> LZ77 {len(lz)}, RL {len(rl)}, Huffman {len(hf)}")
    # Cartridge read test: a known pattern at ROM address 0x8000.
    return (0x8000, bytes(((i * 7 + 3) & 0xFF) for i in range(0x400)))

make_rom("hello", "HELLO DS", "HELO")
make_rom("systest", "SYSTEST", "SYST", extra=systest_data())
make_rom("gfxtest", "GFXTEST", "GFXT")
make_rom("fxtest", "FXTEST", "FXTS")
make_rom("synctest", "SYNCTEST", "SYNC")
