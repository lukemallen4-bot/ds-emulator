@ ARM9 start-up: clear zero-initialised variables, then call main (Thumb).
    .syntax unified
    .section .text.start, "ax"
    .arm
    .global _start
_start:
    ldr     r0, =__bss_start
    ldr     r1, =__bss_end
    mov     r2, #0
1:  cmp     r0, r1
    strlo   r2, [r0], #4
    blo     1b
    ldr     r0, =main
    blx     r0              @ ARMv5: call Thumb code directly
2:  b       2b
