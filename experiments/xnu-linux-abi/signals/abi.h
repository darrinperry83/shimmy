/* AArch64 Linux UAPI layout. Keep independent of Darwin's signal structures.
 * Reference: Linux arch/arm64/include/uapi/asm/{sigcontext,ucontext}.h.
 * Only FPSIMD is currently advertised/supported; SVE/SME contexts are absent. */
#ifndef RDXNU_LINUX_SIGNAL_ABI_H
#define RDXNU_LINUX_SIGNAL_ABI_H
typedef __UINT64_TYPE__ rd_sig_u64;
typedef __UINT32_TYPE__ rd_sig_u32;
struct rd_sig_stack { rd_sig_u64 sp; rd_sig_u32 flags,pad; rd_sig_u64 size; };
struct rd_sig_context {
    rd_sig_u64 fault_address,regs[31],sp,pc,pstate;
    unsigned char reserved[4096] __attribute__((aligned(16)));
};
struct rd_sig_ucontext {
    rd_sig_u64 flags,link;
    struct rd_sig_stack stack;
    rd_sig_u64 mask;
    unsigned char mask_padding[120];
    struct rd_sig_context machine;
};
struct rd_sig_frame { unsigned char info[128]; struct rd_sig_ucontext uc; };
struct rd_sig_fpsimd {
    rd_sig_u32 magic,size,fpsr,fpcr;
    unsigned char vectors[512];
};
_Static_assert(__builtin_offsetof(struct rd_sig_ucontext,machine)==176,"Linux ucontext offset");
_Static_assert(__builtin_offsetof(struct rd_sig_context,reserved)==288,"Linux FPSIMD offset");
_Static_assert(sizeof(struct rd_sig_frame)==4688,"Linux base signal frame");
_Static_assert(sizeof(struct rd_sig_fpsimd)==528,"Linux FPSIMD context");
#endif
