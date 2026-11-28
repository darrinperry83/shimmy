/* Build the restriction in XNU's immutable POSIX credential so IDs and
 * authority are published atomically and native fork inherits both. */
#define RD_ID_CAPS 0xc0U

static unsigned
rd_linux_cap_native_set(kauth_cred_t cred)
{
    unsigned flags=posix_cred_get(cred)->cr_flags;
    if(!(flags&CRF_RDXNU_BOUND_APPLIED))return RDXNU_CAP_NATIVE_SET;
    unsigned packed=(flags&CRF_RDXNU_EXEC_CAPS)>>27;
    return (packed&1U)|((packed&14U)<<5);
}

static unsigned
rd_linux_cap_bound(unsigned flags)
{
    return RDXNU_CAP_NATIVE_SET&~((flags&CRF_RDXNU_BOUND_DENY)>>16);
}

void
rd_linux_cap_status(kauth_cred_t cred,unsigned *effective,unsigned *permitted,unsigned *bounding)
{
    unsigned flags=posix_cred_get(cred)->cr_flags;
    bool root=kauth_cred_getuid(cred)==0;
    *bounding=rd_linux_cap_bound(flags);
    if(flags&CRF_RDXNU_ID_RESTRICTED){
        *effective=(flags&CRF_RDXNU_CAP_EFFECTIVE)>>4;
        *permitted=(flags&CRF_RDXNU_CAP_PERMITTED)>>6;
    }else{
        bool root_identity=root||kauth_cred_getruid(cred)==0||kauth_cred_getsvuid(cred)==0;
        *permitted=root_identity?rd_linux_cap_native_set(cred):0;
        *effective=root?*permitted:0;
    }
}

bool
rd_linux_cap_authorize(kauth_cred_t cred,unsigned bit)
{
    unsigned flags=posix_cred_get(cred)->cr_flags;
    if(flags&CRF_RDXNU_ID_RESTRICTED)
        return (flags&(bit<<4))!=0;
    return kauth_cred_getuid(cred)==0&&(rd_linux_cap_native_set(cred)&bit)!=0;
}

static void
rd_linux_cap_change_uid(kauth_cred_t model,const uint32_t old[3],const uint32_t next[3])
{
    posix_cred_t pc=posix_cred_get(model);
    unsigned flags=pc->cr_flags;
    if(!(flags&CRF_RDXNU_ID_RESTRICTED))return;
    if(old[1]&&!next[1]){
        flags=(flags&~CRF_RDXNU_CAP_EFFECTIVE)|((flags&CRF_RDXNU_CAP_PERMITTED)>>2);
    }else if(!old[1]&&next[1]){
        flags&=~CRF_RDXNU_CAP_EFFECTIVE;
    }
    if(next[0]&&next[1]&&next[2]&&!(flags&CRF_RDXNU_KEEP_CAPS))
        flags&=~(CRF_RDXNU_CAP_EFFECTIVE|CRF_RDXNU_CAP_PERMITTED|CRF_RDXNU_ID_RESTRICTED);
    pc->cr_flags=flags;
}

void
rd_linux_cap_on_exec(proc_t p)
{
    kauth_cred_proc_update(p,PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent,kauth_cred_t model){
            posix_cred_t pc=posix_cred_get(model);
            unsigned old=pc->cr_flags;
            pc->cr_flags&=~(CRF_RDXNU_KEEP_CAPS|CRF_RDXNU_ID_RESTRICTED|
                CRF_RDXNU_CAP_EFFECTIVE|CRF_RDXNU_CAP_PERMITTED|
                CRF_RDXNU_NO_ROOT_OVERRIDE|CRF_RDXNU_BOUND_APPLIED|CRF_RDXNU_EXEC_CAPS);
            if(old&CRF_RDXNU_BOUND_DENY){
                unsigned retained=rd_linux_cap_bound(old);
                unsigned packed=(retained&1U)|((retained>>5)&14U);
                pc->cr_flags|=CRF_RDXNU_BOUND_APPLIED|(packed<<27);
                if((retained&0xc1U)!=0xc1U)pc->cr_flags|=CRF_RDXNU_NO_ROOT_OVERRIDE;
            }
            return old!=(unsigned)pc->cr_flags;
        });
}

int
rd_linux_cap_drop_bound(proc_t p,unsigned capability)
{
    if(capability>40)return EINVAL;
    unsigned bit=(unsigned)((1ULL<<capability)&RDXNU_CAP_NATIVE_SET);
    __block int error=0;
    kauth_cred_proc_update(p,PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent,kauth_cred_t model){
            posix_cred_t pc=posix_cred_get(model);
            unsigned old=pc->cr_flags;
            error=0;
            if(!rd_linux_cap_authorize(parent,0x100U)){
                error=EPERM;
                return false;
            }
            pc->cr_flags|=bit<<16;
            return (unsigned)pc->cr_flags!=old;
        });
    return error;
}

int
rd_linux_cap_keep(proc_t p,bool keep)
{
    kauth_cred_proc_update(p,PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent,kauth_cred_t model){
            posix_cred_t pc=posix_cred_get(model);
            unsigned old=pc->cr_flags;
            if(keep)pc->cr_flags|=CRF_RDXNU_KEEP_CAPS;
            else pc->cr_flags&=~CRF_RDXNU_KEEP_CAPS;
            return old!=(unsigned)pc->cr_flags;
        });
    return 0;
}

int
rd_linux_cap_restrict(proc_t p,unsigned effective,unsigned permitted)
{
    /* UID 0 is confined to the syscall gate during this transition. Avoid
     * publishing a process-wide change while another thread is in a syscall. */
    proc_lock(p);
    struct uthread *first=TAILQ_FIRST(&p->p_uthlist);
    bool single=first&&!TAILQ_NEXT(first,uu_list);
    proc_unlock(p);
    if(!single)return ENOTSUP;
    __block int error=0;
    kauth_cred_proc_update(p,PROC_SETTOKEN_NONE,
        ^bool(kauth_cred_t parent,kauth_cred_t model){
            posix_cred_t pc=posix_cred_get(model);
            unsigned old=pc->cr_flags;
            bool root=pc->cr_uid==0;
            bool root_identity=root||pc->cr_ruid==0||pc->cr_svuid==0;
            unsigned prior=(old&CRF_RDXNU_ID_RESTRICTED)?
                (old&CRF_RDXNU_CAP_PERMITTED)>>6:(root?(rd_linux_cap_native_set(parent)&RD_ID_CAPS):0);
            error=0;
            if((effective&~permitted)||(permitted&~prior)){error=EPERM;return false;}
            if(!root&&effective){error=ENOTSUP;return false;}
            unsigned next=old&~(CRF_RDXNU_ID_RESTRICTED|CRF_RDXNU_CAP_EFFECTIVE|CRF_RDXNU_CAP_PERMITTED);
            if(root_identity||permitted)
                next|=CRF_RDXNU_ID_RESTRICTED|(effective<<4)|(permitted<<6);
            pc->cr_flags=next;
            return next!=old;
        });
    return error;
}
