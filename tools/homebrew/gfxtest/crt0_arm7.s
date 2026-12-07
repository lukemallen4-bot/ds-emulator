@ arm7 start-up: System mode with interrupts allowed (I flag clear - the
@ game still decides which ones via IE/IME), clear zero-initialised
@ variables, then call main (Thumb).
    .syntax unified
    .section .text.start, "ax"
    .arm
    .global _start
_start:
    msr     cpsr_c, #0x1F       @ System mode, IRQ + FIQ allowed
    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b
    ldr     r0, =main
    mov     lr, pc
    bx      r0
2:  b       2b
