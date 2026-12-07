@ Our replacement BIOS "stub". The real DS BIOS is copyrighted, so the
@ emulator does the BIOS calls (SWIs) in C++ (src/ds/hle_bios.cpp). But the
@ CPU still jumps into the BIOS for exceptions, so this tiny piece of ARM
@ code sits at the exception vectors. Its only real job is the IRQ handler,
@ which does exactly what the real BIOS does: save registers, call the
@ game's own handler (whose address the game stored at a fixed place), then
@ return to where the CPU was interrupted.
@ Assembled by tools/hle_bios/build.py into src/ds/hle_bios_stub.h.
    .syntax unified
    .arm

@ ---- ARM9 (at 0xFFFF0000) ----
arm9_vectors:
    b       .                   @ 0x00 reset
    b       .                   @ 0x04 undefined instruction (emulator reports a crash)
    movs    pc, lr              @ 0x08 SWI (handled in C++, never actually reached)
    b       .                   @ 0x0C prefetch abort
    b       .                   @ 0x10 data abort
    b       .                   @ 0x14 (unused)
    b       arm9_irq            @ 0x18 IRQ
    b       .                   @ 0x1C FIQ
arm9_irq:
    stmfd   sp!, {r0-r3, r12, lr}
    mrc     p15, 0, r0, c9, c1, 0   @ where is DTCM? (base in bits 31-12)
    mov     r0, r0, lsr #12
    mov     r0, r0, lsl #12
    add     r0, r0, #0x4000         @ end of the 16 KB DTCM
    add     lr, pc, #0              @ return address = the ldmfd below
    ldr     pc, [r0, #-4]           @ call the game's handler, stored at DTCM + 0x3FFC
    ldmfd   sp!, {r0-r3, r12, lr}
    subs    pc, lr, #4              @ back to the interrupted code (restores CPSR)
arm9_end:

@ ---- ARM7 (at 0x00000000) ----
arm7_vectors:
    b       .
    b       .
    movs    pc, lr
    b       .
    b       .
    b       .
    b       arm7_irq
    b       .
arm7_irq:
    stmfd   sp!, {r0-r3, r12, lr}
    mov     r0, #0x04000000
    add     lr, pc, #0
    ldr     pc, [r0, #-4]           @ game's handler, at 0x03FFFFFC (= 0x0380FFFC)
    ldmfd   sp!, {r0-r3, r12, lr}
    subs    pc, lr, #4
arm7_end:
