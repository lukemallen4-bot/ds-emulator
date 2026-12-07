@ ARM7 start-up: call main (Thumb). The ARM7 has no BLX, so use MOV LR + BX.
    .syntax unified
    .section .text.start, "ax"
    .arm
    .global _start
_start:
    ldr     r0, =main
    mov     lr, pc
    bx      r0
1:  b       1b
