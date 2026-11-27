/* Mount a domain-owned native hierarchy through the normal VFS publication
 * path. Namespaces and resource controllers are not advertised. */
int rd_linux_mount_cgroup(proc_t p,user_addr_t path,user_addr_t data,uint64_t flags)
{
    int error=rd_linux_mount_authorize(p);if(error)return error;
    if(flags&~(1ULL|2|4|8|1024|0x1000000))return ENOTSUP;
    if((flags&1024)&&(flags&0x1000000))return EINVAL;
    char options[256]={};size_t copied=0;
    if(data&&(error=copyinstr(data,options,sizeof(options),&copied)))return error;
    /* These options have no additional effect in the supported initial
     * namespace with no memory controller. Reject all unknown options. */
    for(char *item=options;*item;){char *next=strchr(item,',');if(next)*next++=0;
        if(strcmp(item,"nsdelegate")&&strcmp(item,"memory_recursiveprot"))return EINVAL;
        if(!next)break;item=next;}
    error=rd_cg_register();if(error)return error;
    int native=0;if(flags&1)native|=MNT_RDONLY;if(flags&2)native|=MNT_NOSUID;
    if(flags&4)native|=MNT_NODEV;if(flags&8)native|=MNT_NOEXEC;
    if(flags&1024)native|=MNT_NOATIME;if(flags&0x1000000)native|=MNT_STRICTATIME;
    vfs_context_t ctx=vfs_context_current();struct nameidata nd;
    NDINIT(&nd,LOOKUP,OP_MOUNT,FOLLOW|WANTPARENT|AUDITVNPATH1,UIO_USERSPACE64,path,ctx);
    error=namei(&nd);if(error)return error;
    error=mount_common("rdcgroup",nd.ni_dvp,nd.ni_vp,&nd.ni_cnd,USER_ADDR_NULL,native,0,NULL,ctx,NULL);
    vnode_put(nd.ni_vp);vnode_put(nd.ni_dvp);nameidone(&nd);return error;
}
