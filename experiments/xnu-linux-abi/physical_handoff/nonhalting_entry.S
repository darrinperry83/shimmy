/* T6020 KDK locore handoff marker. The initial CPU enters with x0=0 and
 * x1 pointing at BootArgs. All boot inputs x0-x8 and x16-x30 are preserved.
 * The builder replaces the last branch with one back to entry+8 after replaying
 * the overwritten `mov x8, #4`. The marker never stops the boot.
 */
.text
.globl _rdxnu_nonhalting_handoff
_rdxnu_nonhalting_handoff:
    cbnz    x0, resume
    cbz     x1, resume
    ldr     x9, [x1, #40]       // BootArgs.Video.v_baseAddr
    cbz     x9, resume
    tst     x9, #3
    b.ne    resume
    ldr     x10, [x1, #56]      // v_rowBytes
    cmp     x10, #512
    b.lo    resume
    cmp     x10, #16, lsl #12
    b.hi    resume
    ldr     x11, [x1, #64]      // v_width
    cmp     x11, #128
    b.lo    resume
    ldr     x11, [x1, #72]      // v_height
    cmp     x11, #128
    b.lo    resume
    ldr     x11, [x1, #80]      // low byte of v_depth
    and     x11, x11, #255
    cmp     x11, #32
    b.eq    paint
    cmp     x11, #30
    b.ne    resume
paint:
    // White 96x96 tile at (32,32), inside the validated 128x128 minimum.
    add     x9, x9, x10, lsl #5
    add     x9, x9, #128
    mov     w12, #-1
    mov     x14, #96
row:
    mov     x13, x9
    mov     x15, #96
pixel:
    str     w12, [x13]
    dc      cvac, x13
    add     x13, x13, #4
    subs    x15, x15, #1
    b.ne    pixel
    add     x9, x9, x10
    subs    x14, x14, #1
    b.ne    row
    dsb     sy
resume:
    mov     x8, #4             // Exact instruction displaced at entry+4.
_rdxnu_return_branch:
    b       _rdxnu_return_branch  // Replaced with b entry+8 by the builder.
