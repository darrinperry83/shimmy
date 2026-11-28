/* Translate native directory records while retaining native fileglob offsets
 * and vnode authorization. Cookies stay opaque; never invent seek positions. */
#include <sys/dirent.h>
#include <sys/dirent_private.h>
struct rd_linux_dirent {uint64_t ino;int64_t next;uint16_t length;uint8_t type;char name[];};
_Static_assert(offsetof(struct rd_linux_dirent,name)==19,"Linux dirent64 ABI");
/* Some native filesystems (including Apple's tmpfs) return real seek cookies
 * only in uio_offset, leaving every d_seekoff zero. Read the smallest possible
 * single record in that case, so its end offset belongs to that exact record.
 * Growing by one alignment unit cannot admit a second record. */
static int rd_linux_readdir_one(vnode_t vp,char *buffer,size_t maximum,off_t start,
    size_t *bytes,off_t *next,int *eof,vfs_context_t ctx)
{
    maximum=MIN(maximum,(sizeof(struct direntry)+7)&~7ULL);
    for(size_t size=32;size<=maximum;size+=8){
        UIO_STACKBUF(storage,1);
        uio_t uio=uio_createwithbuffer(1,start,UIO_SYSSPACE,UIO_READ,storage,sizeof(storage));
        uio_addiov(uio,CAST_USER_ADDR_T(buffer),size);int entries=0;
        int error=vnode_readdir64(vp,uio,VNODE_READDIR_EXTENDED|VNODE_READDIR_REQSEEKOFF,eof,&entries,ctx);
        *bytes=size-uio_resid(uio);*next=uio_offset(uio);
        if(!*bytes&&(error==EINVAL||error==ERANGE))continue;
        if(!error&&*bytes&&(*bytes<offsetof(struct direntry,d_name)+1||
            ((struct direntry *)buffer)->d_reclen!=*bytes))return EIO;
        return error;
    }
    return EIO;
}
int rd_linux_getdents(proc_t p,int fd,user_addr_t destination,size_t capacity,user_ssize_t *result)
{
    if(capacity<24)return EINVAL;
    if(capacity>65536)capacity=65536;
    size_t native_size=capacity+sizeof(struct direntry);
    char *native=kalloc_data(native_size,Z_WAITOK|Z_ZERO);
    if(!native)return ENOMEM;
    char *linux=kalloc_data(capacity,Z_WAITOK|Z_ZERO);
    if(!linux){kfree_data(native,native_size);return ENOMEM;}
    vfs_context_t ctx=vfs_context_current();struct fileproc *fp=NULL;vnode_t vp=NULLVP;
    int error;
    struct uthread *atime_thread=NULL;
retry:
    error=fp_getfvp(p,fd,&fp,&vp);if(error)goto done;
    vn_offset_lock(fp->fp_glob);
    if((vnode_t)fp_get_data(fp)!=vp){vn_offset_unlock(fp->fp_glob);fp_drop(p,fd,fp,0);goto retry;}
    if(!(fp->fp_glob->fg_flag&FREAD)){error=EBADF;goto drop;}
    error=vnode_getwithref(vp);if(error)goto drop;
    if(!vnode_isdir(vp)){error=ENOTDIR;goto put;}
#if CONFIG_MACF
    error=mac_file_check_change_offset(vfs_context_ucred(ctx),fp->fp_glob);
    if(!error)error=mac_vnode_check_readdir(ctx,vp);
    if(error)goto put;
#endif
    if(fp->fp_glob->fg_lflags&FG_RDXNU_NOATIME){
        struct uthread *ut=current_uthread();
        if(!(ut->uu_flag&UT_ATIME_UPDATE)){ut->uu_flag|=UT_ATIME_UPDATE;atime_thread=ut;}
    }
    off_t start=fp->fp_glob->fg_offset,next=start;int eof=0,entries=0;
    UIO_STACKBUF(storage,1);
    uio_t uio=uio_createwithbuffer(1,start,UIO_SYSSPACE,UIO_READ,storage,sizeof(storage));
    uio_addiov(uio,CAST_USER_ADDR_T(native),native_size);
    error=vnode_readdir64(vp,uio,VNODE_READDIR_EXTENDED|VNODE_READDIR_REQSEEKOFF,&eof,&entries,ctx);
    if(error)goto put;
    size_t bytes=native_size-uio_resid(uio),input=0,output=0;
    bool single=false;
    off_t single_next=start;
    if(bytes>=offsetof(struct direntry,d_name)+1&&
        !((struct direntry *)native)->d_seekoff){
        single=true;
        error=rd_linux_readdir_one(vp,native,native_size,start,&bytes,&single_next,&eof,ctx);
        if(error)goto put;
    }
    while(input<bytes){
        struct direntry *entry=(struct direntry *)(native+input);
        if(bytes-input<offsetof(struct direntry,d_name)+1||
            entry->d_reclen<offsetof(struct direntry,d_name)+1||entry->d_reclen>bytes-input||
            entry->d_namlen>MAXPATHLEN-1||
            offsetof(struct direntry,d_name)+entry->d_namlen>=entry->d_reclen||
            entry->d_name[entry->d_namlen]){error=EIO;goto put;}
        size_t length=(19+entry->d_namlen+1+7)&~7ULL;
        if(length>capacity-output){if(!output)error=EINVAL;break;}
        off_t cookie=entry->d_seekoff;
        if(!cookie&&input+entry->d_reclen==bytes)cookie=single?single_next:uio_offset(uio);
        if(!cookie){error=ENOTSUP;goto put;}
        struct rd_linux_dirent *out=(struct rd_linux_dirent *)(linux+output);
        out->ino=entry->d_ino;out->next=cookie;out->length=(uint16_t)length;out->type=entry->d_type;
        memcpy(out->name,entry->d_name,entry->d_namlen+1);
        output+=length;input+=entry->d_reclen;next=cookie;
        if(single&&input==bytes&&output<capacity&&!eof){
            error=rd_linux_readdir_one(vp,native,native_size,next,&bytes,&single_next,&eof,ctx);
            if(error){if(output)error=0;break;}
            input=0;
        }
    }
    if(!error){
        error=copyout(linux,destination,output);
        if(!error){fp->fp_glob->fg_offset=output?next:single?single_next:uio_offset(uio);*result=output;}
    }
put:
    if(atime_thread)atime_thread->uu_flag&=~UT_ATIME_UPDATE;
    vnode_put(vp);
drop:
    vn_offset_unlock(fp->fp_glob);fp_drop(p,fd,fp,0);
done:
    kfree_data(linux,capacity);kfree_data(native,native_size);return error;
}
