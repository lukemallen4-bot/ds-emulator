# Generates the ARM test programs used in tests/test_arm_exec.cpp and
# tests/test_arm_memory.cpp: assembles each with llvm-mc, links at 0x1000
# with ld.lld, and prints C++ arrays. Needs llvm-mc, ld.lld, llvm-objcopy.
# Lines written as ".word 0x... @ text" are raw encodings LLVM won't
# assemble (ARM "unpredictable" cases); the text after @ becomes the comment.
import subprocess, sys, re, os, tempfile
progs = {
# --- Step 2a (tests/test_arm_exec.cpp) ---
"adds_overflow": "mvn r1, #0x80000000\nadds r0, r1, #1",
"subs_equal": "mov r0, #5\nsubs r1, r0, #5",
"subs_less": "mov r0, #3\nsubs r1, r0, #5",
"add64": "mvn r0, #0\nmov r1, #1\nadds r0, r0, #1\nadc r1, r1, #0",
"sub64": "mov r0, #0\nmov r1, #1\nsubs r0, r0, #1\nsbc r1, r1, #0",
"rsb_neg": "mov r0, #10\nrsb r1, r0, #0",
"lsl_carry": "mov r1, #0x80000001\nmovs r0, r1, lsl #1",
"lsr32": "mov r1, #0x80000001\nmovs r0, r1, lsr #32",
"asr32": "mov r1, #0x80000001\nmovs r0, r1, asr #32",
"rrx": "mov r1, #3\nsubs r2, r1, #0\nmovs r0, r1, rrx",
"reg_shift_big": "mov r1, #1\nmov r2, #32\nmovs r0, r1, lsl r2\nmov r2, #33\nmovs r3, r1, lsl r2",
"ror_reg32": "mov r1, #0x80000001\nmov r2, #32\nmovs r0, r1, ror r2",
"imm_rot_carry": "movs r0, #0x80000000\nands r1, r0, #0xFF",
"conditional": "mov r0, #1\ncmp r0, #1\nmoveq r1, #11\nmovne r2, #22",
"loop_sum": "mov r0, #10\nmov r1, #0\nloop:\nadd r1, r1, r0\nsubs r0, r0, #1\nbne loop",
"bl_call": "bl func\nmov r2, #2\nb done\nfunc:\nmov r1, #1\nbx lr\ndone:",
"bx_thumb": "add r0, pc, #1\nbx r0",
"msr_mode": "mrs r0, cpsr\nbic r0, r0, #0x1F\norr r0, r0, #0x12\nmsr cpsr_c, r0\nmov sp, #0x100",
"user_msr": "mrs r0, cpsr\norr r0, r0, #0x1F\nmsr cpsr_c, r0\nmsr cpsr_f, #0xF0000000",
"swi": "swi #5",
"movs_pc_lr": "movs pc, lr",
"clz": "clz r0, r1",
"pc_operand": "mov r0, pc\nadd r3, pc, r1, lsl r2",
"blx_imm": "blx target\nnop\ntarget:",
# --- Step 2b (tests/test_arm_memory.cpp) ---
"ldr_modes": "ldr r0, [r1]\nldr r2, [r1, #4]!\nldr r3, [r1], #4\nldr r4, [r1, #-8]\nldr r5, [r1, -r6, lsl #2]",
"ldr_misaligned": "ldr r0, [r1]",
"store_bytes": "str r0, [r1]\nstrb r0, [r1, #5]\nldrb r2, [r1, #1]\nldrb r3, [r1, #5]",
"ldr_pc": "ldr pc, [r1]",
"str_pc": "str pc, [r1]",
"ldr_base_wb": ".word 0xE4911004 @ ldr r1, [r1], #4",
"ldr_literal": "ldr r0, [pc, #0]\nb skip\n.word 0xDEADBEEF\nskip:",
"halfwords": "ldrh r0, [r1]\nldrsh r2, [r1, #2]\nldrsb r3, [r1, #2]\nldrsb r4, [r1, #1]\nstrh r5, [r1, #4]\nldrh r6, [r1, #4]!",
"ldrh_odd": "ldrh r0, [r1]\nldrsh r2, [r1]",
"ldrd_strd": "strd r2, r3, [r1]\nldrd r4, r5, [r1]",
"push_pop": "mov sp, #0x3000\nmov r0, #1\nmov r1, #2\nmov r2, #3\npush {r0-r2}\nmov r0, #0\nmov r1, #0\nmov r2, #0\npop {r0-r2}",
"ldm_stm_modes": "stmia r0!, {r1, r2}\nldmdb r0!, {r3, r4}\nstmib r0, {r1, r2}\nadd r0, r0, #8\nldmda r0, {r5, r6}",
"pop_pc": "pop {pc}",
"stm_user": "stmia r0, {sp, lr}^",
"ldm_user": "ldmia r0, {sp, lr}^",
"ldm_eret": "ldmia sp!, {r0, pc}^",
"stm_base_first": ".word 0xE8A00003 @ stmia r0!, {r0, r1}",
"stm_base_second": ".word 0xE8A10003 @ stmia r1!, {r0, r1}",
"ldm_base_first": ".word 0xE8B00003 @ ldmia r0!, {r0, r1}",
"ldm_base_last": ".word 0xE8B10003 @ ldmia r1!, {r0, r1}",
"stm_empty": ".word 0xE8A00000 @ stmia r0!, {} (empty list)",
"multiply": "mul r0, r1, r2\nmla r3, r1, r2, r0\nmov r4, #0\nmuls r5, r4, r1",
"multiply_long": "umull r0, r1, r2, r3\nsmull r4, r5, r2, r3\numlal r0, r1, r3, r3\nsmulls r6, r7, r2, r3",
"swap": "swp r0, r2, [r1]\nswpb r3, r4, [r1]",
"saturating": "qadd r0, r1, r2\nqsub r3, r2, r1\nqsub r5, r4, r2\nqdadd r6, r2, r1",
"qadd_plain": "qadd r0, r2, r2",
"smul16": "smulbb r0, r1, r2\nsmultt r4, r1, r2\nsmlabt r5, r1, r2, r3\nsmulwb r6, r1, r2\nsmlawt r7, r1, r2, r3\nsmlalbb r8, r9, r1, r2",
"smla_overflow": "smlabb r11, r1, r2, r10",
"bkpt": "bkpt #0",
"cp15": "mrc p15, 0, r0, c0, c0, 0\nmcr p15, 0, r1, c1, c0, 0\nswi #0",
"cp15_halt": "mcr p15, 0, r0, c7, c0, 4\nmov r1, #1",
}
out=[]
for name, src in progs.items():
    with tempfile.TemporaryDirectory() as d:
        s=os.path.join(d,"a.s"); o=os.path.join(d,"a.o"); b=os.path.join(d,"a.bin")
        open(s,"w").write(".syntax unified\n.arm\n"+src+"\n")
        r=subprocess.run(["llvm-mc","-triple=armv5te","-filetype=obj",s,"-o",o],capture_output=True,text=True)
        if r.returncode: print(name, r.stderr); sys.exit(1)
        e=os.path.join(d,"a.elf")
        subprocess.run(["ld.lld","-Ttext=0x1000","-e","0x1000",o,"-o",e],check=True,capture_output=True)
        subprocess.run(["llvm-objcopy","-O","binary","--only-section=.text",e,b],check=True)
        data=open(b,"rb").read()
        words=[int.from_bytes(data[i:i+4],"little") for i in range(0,len(data),4)]
        lines=[l.strip() for l in src.split("\n") if l.strip() and not l.strip().endswith(":")]
        assert len(lines)==len(words),(name,lines,words)
        body="\n".join(f"        0x{w:08X},  // {l}" for w,l in zip(words,[re.sub(r"^\.word 0x[0-9A-Fa-f]+ @ ","",l) for l in lines]))
        out.append(f"    const std::vector<uint32_t> {name} = {{\n{body}\n    }};")
print("\n".join(out))
