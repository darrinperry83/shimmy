/* Linux AArch64 statfs: copy real native counters and flags, no invented mounts. */
struct rd_linux_statfs {int64_t type,bsize;uint64_t blocks,bfree,bavail,files,ffree;int32_t fsid[2];int64_t namelen,frsize,flags,spare[4];};
_Static_assert(sizeof(struct rd_linux_statfs)==120,"Linux statfs ABI");
static int rd_linux_statfs_copyout(const struct statfs64 *s,user_addr_t address)
{
    struct rd_linux_statfs out={};
    if((!strcmp(s->f_fstypename,"tmpfs")||!strcmp(s->f_fstypename,"rddevfs")))out.type=0x1021994;
    else if(!strcmp(s->f_fstypename,"rddevpts"))out.type=0x1cd1;
    else if(!strcmp(s->f_fstypename,"rdcgroup"))out.type=0x63677270;
    else if(!strcmp(s->f_fstypename,"rdprocfs"))out.type=0x9fa0;
    else if(!strcmp(s->f_fstypename,"rdsysfs"))out.type=0x62656572;
    else if(!strcmp(s->f_fstypename,"apfs"))out.type=0x4253584e;
    else if(!strcmp(s->f_fstypename,"devfs"))out.type=0x1373;
    else return ENOTSUP;
    out.bsize=s->f_bsize;out.frsize=s->f_bsize;out.blocks=s->f_blocks;
    out.bfree=s->f_bfree;out.bavail=s->f_bavail;out.files=s->f_files;out.ffree=s->f_ffree;
    out.fsid[0]=s->f_fsid.val[0];out.fsid[1]=s->f_fsid.val[1];out.namelen=255;
    out.flags=0x20; /* ST_VALID */
    if(s->f_flags&MNT_RDONLY)out.flags|=1;
    if(s->f_flags&MNT_NOSUID)out.flags|=2;
    if(s->f_flags&MNT_NODEV)out.flags|=4;
    if(s->f_flags&MNT_NOEXEC)out.flags|=8;
    if(s->f_flags&MNT_NOATIME)out.flags|=1024;
    return copyout(&out,address,sizeof(out));
}
