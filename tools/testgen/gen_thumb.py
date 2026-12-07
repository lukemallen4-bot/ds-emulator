# Generates the programs in tests/test_thumb.cpp.
# Assemble Thumb (and mixed ARM/Thumb) test programs with llvm-mc, link at
# 0x1000 with ld.lld, and print them as C++ halfword arrays commented with
# llvm-objdump's disassembly.
import subprocess, sys, os, re, tempfile
progs = {
"t_shift_imm": "movs r1, #1\nlsls r0, r1, #31\nlsrs r2, r0, #31\nasrs r3, r0, #31\nlsrs r4, r1, #1",
"t_addsub": "movs r0, #5\nadds r1, r0, #3\nsubs r2, r0, #5\nadds r3, r0, r1\nsubs r4, r0, r1",
"t_imm8": "movs r0, #200\ncmp r0, #200\nadds r0, #55\nsubs r0, #255",
"t_logic": "movs r2, r0\nands r2, r1\nmovs r3, r0\neors r3, r1\nmovs r4, r0\norrs r4, r1\nmovs r5, r0\nbics r5, r1\nmvns r6, r1\nrsbs r7, r1, #0",
"t_mul_shift": "muls r0, r1, r0\nmovs r2, #1\nmovs r3, #33\nlsls r2, r3\nmovs r4, #3\nmovs r5, #1\nrors r4, r5",
"t_carry": "movs r0, #0\nmvns r1, r0\nadds r1, #1\nmovs r2, #5\nadcs r2, r0\nsbcs r2, r0\ncmn r2, r2",
"t_hireg": "mov r8, r0\nadd r8, r1\nmov r2, r8\ncmp r8, r2\nmov r3, pc",
"t_loadstore": "ldr r0, [r1]\nldr r2, [r1, #4]\nldrb r3, [r1, #1]\nldrh r4, [r1, #2]\nmovs r5, #4\nldr r6, [r1, r5]\nldrsb r7, [r1, r5]\nstrb r0, [r1, #8]\nstrh r0, [r1, #10]\nstr r0, [r1, #12]\nldrsh r5, [r1, r5]",
"t_literal_sp": "ldr r0, =0xCAFEBABE\nadd r1, sp, #8\n.short 0xA201\nsub sp, #16\nadd sp, #4\nstr r0, [sp, #4]\nldr r3, [sp, #4]\nb done\n.ltorg\ndone:",
"t_push_pop": "movs r0, #1\nmovs r1, #2\npush {r0, r1, lr}\nmovs r0, #0\nmovs r1, #0\npop {r0, r1}\nadd sp, #4",
"t_pop_pc": "pop {pc}",
"t_ldm_stm": "stmia r0!, {r1, r2}\nsubs r0, #8\nldmia r0!, {r3, r4}\nsubs r0, #8\nldm r0, {r0, r5}",
"t_loop": "movs r0, #10\nmovs r1, #0\nloop:\nadds r1, r1, r0\nsubs r0, #1\nbne loop",
"t_bl": "bl func\nmovs r2, #2\nb done\nfunc:\nmovs r1, #1\nbx lr\ndone:",
"t_to_arm_and_back": "bx pc\nnop\n.arm\nmov r1, #7\nadd r2, pc, #1\nbx r2\n.thumb\nmovs r3, #9",
"t_blx_arm": "blx arm_func\nmovs r2, #2\nb done\n.arm\narm_func:\nmov r1, #1\nbx lr\n.thumb\ndone:",
"t_swi_return": "svc #1\nmovs r0, #5",
"t_undefined": ".short 0xDE00",
"t_bkpt": "bkpt #0",
}
out = []
for name, src in progs.items():
    with tempfile.TemporaryDirectory() as d:
        s, o, e, b = (os.path.join(d, x) for x in ("a.s", "a.o", "a.elf", "a.bin"))
        open(s, "w").write(".syntax unified\n.eabi_attribute 6, 4\n.thumb\n" + src + "\n")
        r = subprocess.run(["llvm-mc", "-triple=armv5te", "-filetype=obj", s, "-o", o], capture_output=True, text=True)
        if r.returncode: print(name, r.stderr); sys.exit(1)
        subprocess.run(["ld.lld", "-Ttext=0x1000", "-e", "0x1000", o, "-o", e], check=True, capture_output=True)
        subprocess.run(["llvm-objcopy", "-O", "binary", "--only-section=.text", e, b], check=True)
        data = open(b, "rb").read()
        dis = subprocess.run(["llvm-objdump", "-d", "--no-leading-addr", "--mattr=+v5te", e],
                             capture_output=True, text=True).stdout
        # lines look like: "<tab>01 21        <tab>movs<tab>r1, #1"
        comments = {}
        addr_dis = subprocess.run(["llvm-objdump", "-d", "--mattr=+v5te", e], capture_output=True, text=True).stdout
        for line in addr_dis.splitlines():
            m = re.match(r"\s*([0-9a-f]+):\s+((?:[0-9a-f]{2,8} )+)\s*(.*)", line)
            if m:
                a = int(m.group(1), 16); text = re.sub(r"\s+", " ", m.group(3)).strip()
                text = re.sub(r"\s*@.*", "", text)
                comments[a] = text
        halves = [int.from_bytes(data[i:i+2], "little") for i in range(0, len(data), 2)]
        lines = []
        for i, h in enumerate(halves):
            a = 0x1000 + 2 * i
            c = comments.get(a, "")
            lines.append(f"    0x{h:04X},  // {c}".rstrip() if c else f"    0x{h:04X},")
        out.append(f"const ThumbProgram {name} = {{\n" + "\n".join(lines) + "\n};")
print("\n".join(out))
