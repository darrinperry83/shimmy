/* Parent returns on its original stack; the child starts on the supplied stack. */
.text
.p2align 2
.global rd_clone_vfork
.type rd_clone_vfork,%function
rd_clone_vfork:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    mov x9, x2
    mov x10, x3
    mov x2, #0
    mov x3, #0
    mov x4, #0
    mov x8, #220
    svc #0
    cbnz x0, 1f
    mov x29, #0
    mov x0, x10
    blr x9
    mov x0, #125
    mov x8, #93
    svc #0
    brk #0
1:
    ldp x29, x30, [sp], #16
    ret
.size rd_clone_vfork,.-rd_clone_vfork
.section .note.GNU-stack,"",%progbits
