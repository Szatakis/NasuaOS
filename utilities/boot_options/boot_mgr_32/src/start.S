#if defined(__arm__)
    .section .text.start
    .global _start
_start:
    mov r4, r2
    ldr sp, =stack_top
    mov r0, r4
    bl kmain
1:  wfi
    b 1b

    .global boot_jump
boot_jump:
    mov r2, r1
    bx r0
    .section .note.GNU-stack,"",%progbits
#elif defined(__riscv)
    .section .text.start
    .global _start
_start:
    .option push
    .option norelax
    la gp, __global_pointer$
    .option pop
    la sp, stack_top
    mv a0, a1
    call kmain
1:  wfi
    j 1b

    .global boot_jump
boot_jump:
    mv t0, a0
    jr t0
    .section .note.GNU-stack,"",@progbits
#else
#error Unsupported boot manager architecture
#endif
