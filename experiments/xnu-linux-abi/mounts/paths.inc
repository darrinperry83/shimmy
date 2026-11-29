/* Mountpoint and installer path operations use the same native lookup,
 * credentials and MAC policy as all other XNU filesystem operations. */
#include <sys/stdio.h>
int rd_linux_fsync(proc_t, int, bool);
int rd_linux_chroot(proc_t, user_addr_t);
int rd_linux_mknodat(proc_t, int, user_addr_t, mode_t);
int rd_linux_record_lock(proc_t, int, unsigned, user_addr_t);
int rd_linux_dupfd_query(proc_t,int,int,int32_t *);
int rd_linux_interval_timer(proc_t, bool, unsigned, user_addr_t, user_addr_t);
int rd_linux_utimensat(int, user_addr_t, user_addr_t, uint32_t);
static int64_t rd_linux_mount_paths(struct proc *p,arm_saved_state_t *state,uint64_t nr)
{
    uint64_t a0=get_saved_state_reg(state,0),a1=get_saved_state_reg(state,1);
    uint64_t a2=get_saved_state_reg(state,2),a3=get_saved_state_reg(state,3),a4=get_saved_state_reg(state,4);
    int32_t result=0;int error;
    int fd=(int)a0==-100?AT_FDCWD:(int)a0;
    /* Linux AT_EMPTY_PATH selects the held open description, including
     * O_PATH. Reuse native fd operations so DAC, MAC, read-only mounts and
     * vnode lifetime checks remain authoritative after rename or unlink. */
    if ((nr == 54 || nr == 452) && ((nr == 54 ? a4 : a3) & 0x1000)) {
        uint64_t flags = nr == 54 ? a4 : a3;
        if (flags & ~(0x1000ULL | 0x100ULL)) return -22;
        char first;
        error = copyin(a1, &first, sizeof(first));
        if (error) return -rd_linux_errno(error);
        if (!first) {
            if (fd == AT_FDCWD) {
                /* An empty descriptor-relative cwd reference is ".". */
                return -95;
            }
            if (nr == 54) {
                struct fchown_args args = {.fd = fd, .uid = (uid_t)a2, .gid = (gid_t)a3};
                error = fchown(p, &args, &result);
            } else {
                struct fchmod_args args = {.fd = fd, .mode = (int)(a2 & 07777)};
                error = fchmod(p, &args, &result);
            }
            return error ? -rd_linux_errno(error) : 0;
        }
        if (nr == 54) a4 &= ~0x1000ULL;
        else a3 &= ~0x1000ULL;
    }
    if(nr==25&&a1==1027){
        error=rd_linux_dupfd_query(p,(int)a0,(int)a2,&result);
        return error?-rd_linux_errno(error):result;
    }else if(nr==25){
        error=rd_linux_record_lock(p,(int)a0,(unsigned)a1,a2);
    }else if(nr==82||nr==83){
        error=rd_linux_fsync(p,(int)a0,nr==83);
    }else if(nr==88){
        error=rd_linux_utimensat(fd,a1,a2,(uint32_t)a3);
    }else if(nr==102||nr==103){
        error=rd_linux_interval_timer(p,nr==103,(unsigned)a0,a1,a2);
    }else if(nr==32){
        struct flock_args args={.fd=(int)a0,.how=(int)a1};error=sys_flock(p,&args,&result);
    }else if(nr==49){
        struct chdir_args args={.path=a0};error=sys_chdir(p,&args,&result);
    }else if(nr==50){
        struct fchdir_args args={.fd=(int)a0};error=sys_fchdir(p,&args,&result);
    }else if(nr==51){
        error=rd_linux_chroot(p,a0);
    }else if(nr==33){
        error=rd_linux_mknodat(p,fd,a1,(mode_t)a2);
    }else if(nr==34){
        struct mkdirat_args args={.fd=fd,.path=a1,.mode=(int)(a2&07777)};
        error=mkdirat(p,&args,&result);
    }else if(nr==36){
        struct symlinkat_args args={.path1=a0,.fd=(int)a1==-100?AT_FDCWD:(int)a1,.path2=a2};
        error=symlinkat(p,&args,&result);
    }else if(nr==37){
        if(a4&~0x400ULL)return -95;
        struct linkat_args args={.fd1=fd,.path=a1,.fd2=(int)a2==-100?AT_FDCWD:(int)a2,.link=a3,.flag=(a4&0x400)?AT_SYMLINK_FOLLOW:0};
        error=linkat(p,&args,&result);
    }else if(nr==38||nr==276){
        if(nr==38||!a4){
            struct renameat_args args={.fromfd=fd,.from=a1,.tofd=(int)a2==-100?AT_FDCWD:(int)a2,.to=a3};
            error=renameat(p,&args,&result);
        }else{
            if(a4&~3ULL)return -95;if(a4==3)return -22;
            struct renameatx_np_args args={.fromfd=fd,.from=a1,.tofd=(int)a2==-100?AT_FDCWD:(int)a2,.to=a3,.flags=(a4&1)?RENAME_EXCL:RENAME_SWAP};
            error=renameatx_np(p,&args,&result);
        }
    }else if(nr==52){
        struct fchmod_args args={.fd=(int)a0,.mode=(int)(a1&07777)};error=fchmod(p,&args,&result);
    }else if(nr==53||nr==452){
        if(nr==452&&(a3&~0x100ULL))return -95;
        struct fchmodat_args args={.fd=fd,.path=a1,.mode=(int)(a2&07777),.flag=(nr==452&&(a3&0x100))?AT_SYMLINK_NOFOLLOW:0};
        error=fchmodat(p,&args,&result);
    }else if(nr==54){
        if(a4&~0x100ULL)return -95;
        struct fchownat_args args={.fd=fd,.path=a1,.uid=(uid_t)a2,.gid=(gid_t)a3,.flag=(a4&0x100)?AT_SYMLINK_NOFOLLOW:0};
        error=fchownat(p,&args,&result);
    }else{
        struct fchown_args args={.fd=(int)a0,.uid=(uid_t)a1,.gid=(gid_t)a2};error=fchown(p,&args,&result);
    }
    return error?-rd_linux_errno(error):0;
}
