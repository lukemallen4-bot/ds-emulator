# Differential test: random instructions + random register values, run on
# our CPU and on Unicorn's ARM946 model (Unicorn is built on QEMU);
# compare every register and the N Z C V Q T flags.
#
#   pip install unicorn
#   python tools/fuzz/diff.py build/cpu_fuzz_harness[.exe] [count] [seed]
#
# Covers ARM data processing (all ops/shifts/conditions), multiplies, long
# multiplies, QADD family, SMLAxy family, CLZ, MRS/MSR flags, and Thumb
# formats 1-5. Fields the ARM manual says "should be zero" are kept zero,
# because Unicorn rejects those encodings (real chips ignore the bits).
import random, subprocess, sys
from unicorn import *
from unicorn.arm_const import *

HARNESS = sys.argv[1] if len(sys.argv) > 1 else "build/cpu_fuzz_harness"
N = int(sys.argv[2]) if len(sys.argv) > 2 else 20000
random.seed(int(sys.argv[3]) if len(sys.argv) > 3 else 1)
CODE = 0x1000
EDGE = [0, 1, 2, 31, 32, 33, 0x7F, 0x80, 0xFF, 0x7FFF, 0x8000, 0xFFFF,
        0x7FFFFFFF, 0x80000000, 0x80000001, 0xFFFFFFFE, 0xFFFFFFFF]
def rv(): return random.choice(EDGE) if random.random() < 0.4 else random.getrandbits(32)
def lo(): return random.randrange(0, 15)   # r0-r14 (no PC)

def arm_dp():
    opc = random.randrange(16); s = random.randrange(2)
    if 8 <= opc <= 11: s = 1
    imm = random.randrange(2); cond = 0xE if random.random() < 0.7 else random.randrange(15)
    if imm: op2 = random.getrandbits(12)
    elif random.randrange(2): op2 = (random.randrange(15) << 8) | (random.randrange(4) << 5) | 0x10 | lo()
    else: op2 = (random.randrange(32) << 7) | (random.randrange(4) << 5) | lo()
    rn, rd = lo(), lo()
    if opc in (13, 15): rn = 0        # MOV/MVN: Rn should be zero
    if 8 <= opc <= 11: rd = 0         # TST/TEQ/CMP/CMN: Rd should be zero
    return (cond << 28) | (imm << 25) | (opc << 21) | (s << 20) | (rn << 16) | (rd << 12) | op2
def arm_mul():
    rd, rn, rs, rm = lo(), lo(), lo(), lo()
    a_s = random.randrange(4)
    if not (a_s & 2): rn = 0          # MUL (no accumulate): Rn should be zero
    return 0xE0000090 | (a_s << 20) | (rd << 16) | (rn << 12) | (rs << 8) | rm
def arm_mull():
    hi, lo_ = random.sample(range(15), 2)
    return 0xE0800090 | (random.randrange(8) << 20) | (hi << 16) | (lo_ << 12) | (lo() << 8) | lo()
def arm_q():
    return 0xE1000050 | (random.randrange(4) << 21) | (lo() << 16) | (lo() << 12) | lo()
def arm_smla():
    kind = random.randrange(4)
    if kind == 2:  # SMLAL: RdHi != RdLo
        hi, lo_ = random.sample(range(15), 2); a, b = hi, lo_
    else: a, b = lo(), lo()
    xy = random.randrange(4)
    if kind == 3 or (kind == 1 and (xy & 1)): b = 0   # SMULxy / SMULWy: Rn should be zero
    return 0xE1000080 | (kind << 21) | (a << 16) | (b << 12) | (lo() << 8) | (xy << 5) | lo()
def arm_clz():
    return 0xE16F0F10 | (lo() << 12) | lo()
def arm_mrs_msr():
    if random.randrange(2): return 0xE10F0000 | (lo() << 12)       # MRS Rd, CPSR
    return 0xE328F000 | random.getrandbits(12)                     # MSR CPSR_f, #imm
def th_fmt1(): return (random.randrange(3) << 11) | (random.randrange(32) << 6) | (random.randrange(8) << 3) | random.randrange(8)
def th_fmt2(): return 0x1800 | (random.randrange(4) << 9) | (random.randrange(8) << 6) | (random.randrange(8) << 3) | random.randrange(8)
def th_fmt3(): return 0x2000 | (random.randrange(4) << 11) | (random.randrange(8) << 8) | random.getrandbits(8)
def th_fmt4(): return 0x4000 | (random.randrange(16) << 6) | (random.randrange(8) << 3) | random.randrange(8)
def th_fmt5():
    while True:
        o = random.randrange(3); hd = random.randrange(15); hs = random.randrange(15)
        if hd < 8 and hs < 8 and o != 1: continue  # unpredictable low/low forms on v5
        return 0x4400 | (o << 8) | ((hd & 8) << 4) | (hs << 3) | (hd & 7)

GENS = [("A", arm_dp, 6), ("A", arm_mul, 1), ("A", arm_mull, 1), ("A", arm_q, 1),
        ("A", arm_smla, 1), ("A", arm_clz, 1), ("A", arm_mrs_msr, 1),
        ("T", th_fmt1, 1), ("T", th_fmt2, 1), ("T", th_fmt3, 1), ("T", th_fmt4, 2), ("T", th_fmt5, 1)]
pool = [g for g in GENS for _ in range(g[2])]

cases = []
for _ in range(N):
    kind, gen, _w = random.choice(pool)
    op = gen()
    regs = [rv() for _ in range(13)] + [rv() & ~3, rv() & ~1, CODE]
    cpsr = (random.getrandbits(4) << 28) | 0x13 | (0x20 if kind == "T" else 0)
    cases.append((kind, op, regs, cpsr))

inp = "".join(f"{k} {op:x} " + " ".join(f"{r:x}" for r in regs) + f" {cpsr:x}\n" for k, op, regs, cpsr in cases)
ours = subprocess.run([HARNESS], input=inp, capture_output=True, text=True).stdout.splitlines()

REGS = [UC_ARM_REG_R0 + i for i in range(13)] + [UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC]
mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
mu.ctl_set_cpu_model(UC_CPU_ARM_946)
mu.mem_map(0, 0x10000)
fails = 0; skipped = 0
for (kind, op, regs, cpsr), line in zip(cases, ours):
    mu.mem_write(CODE, op.to_bytes(4 if kind == "A" else 2, "little"))
    mu.ctl_remove_cache(CODE, CODE + 4)
    mu.reg_write(UC_ARM_REG_CPSR, cpsr)
    for i, r in enumerate(REGS[:15]): mu.reg_write(r, regs[i])
    try:  # (the cache flush above matters: Unicorn caches translated code)
        mu.emu_start(CODE | (1 if kind == "T" else 0), 0, count=1)
    except UcError as e:
        skipped += 1; continue
    theirs = [mu.reg_read(r) for r in REGS[:15]] + [mu.reg_read(UC_ARM_REG_PC), mu.reg_read(UC_ARM_REG_CPSR)]
    got = [int(x, 16) for x in line.split()[:17]]
    mask_ok = all(got[i] == theirs[i] for i in range(16)) and (got[16] & 0xF8000020) == (theirs[16] & 0xF8000020)
    if not mask_ok:
        fails += 1
        if fails <= 15:
            diffs = [f"r{i}: ours {got[i]:08x} unicorn {theirs[i]:08x}" for i in range(16) if got[i] != theirs[i]]
            if (got[16] ^ theirs[16]) & 0xF8000020: diffs.append(f"cpsr: ours {got[16]:08x} unicorn {theirs[16]:08x}")
            print(f"MISMATCH {kind} {op:08x} in cpsr={cpsr:08x}: " + "; ".join(diffs))
print(f"{N} cases, {skipped} skipped by Unicorn, {fails} mismatches")
