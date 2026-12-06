// SPDX-License-Identifier: MIT
// Raw m1n1 stage-two probe. The chainloader enters at image base + 0x800
// with x0 pointing to XNU BootArgs. Draw a white tile and wait for power-off.

.section __TEXT,__text,regular,pure_instructions
.space 0x800

.globl _rdxnu_framebuffer_probe
_rdxnu_framebuffer_probe:
    cbz     x0, wait_for_poweroff

    // m1n1 struct boot_args.video, using the XNU boot protocol layout.
    ldr     x1, [x0, #40]   // Framebuffer physical address.
    ldr     x2, [x0, #56]   // Bytes per row.
    ldr     x3, [x0, #64]   // Width in pixels.
    ldr     x4, [x0, #72]   // Height in pixels.
    ldr     x5, [x0, #80]   // Depth and display flags.

    cbz     x1, wait_for_poweroff
    tst     x1, #3
    b.ne    wait_for_poweroff
    tst     x2, #3
    b.ne    wait_for_poweroff
    and     x5, x5, #0xff
    cmp     x5, #32
    b.eq    check_dimensions
    cmp     x5, #30
    b.ne    wait_for_poweroff
check_dimensions:
    cmp     x3, #128
    b.lo    wait_for_poweroff
    cmp     x4, #128
    b.lo    wait_for_poweroff
    cmp     x2, #512
    b.lo    wait_for_poweroff
    cmp     x2, #16, lsl #12
    b.hi    wait_for_poweroff

    // Paint only a 96 x 96 tile starting at row and column 32.
    add     x1, x1, x2, lsl #5
    add     x1, x1, #128
    mov     w6, #-1
    mov     x7, #96
paint_row:
    mov     x8, x1
    mov     x9, #96
paint_pixel:
    str     w6, [x8], #4
    subs    x9, x9, #1
    b.ne    paint_pixel
    add     x1, x1, x2
    subs    x7, x7, #1
    b.ne    paint_row
    dsb     sy

wait_for_poweroff:
    wfe
    b       wait_for_poweroff
