"""Back Linux proc OOM adjustment with native memorystatus priorities."""
from pathlib import Path

from elf_prepare import replace_once

HERE = Path(__file__).resolve().parent


def overlay(root, edits):
    path = root / 'bsd/kern/kern_sig.c'
    before, data = edits[path]
    text = replace_once(data.decode(), '    uint64_t cgroup;\n    bool alive;',
                        '    uint64_t cgroup;\n    short oom_score, oom_floor;\n    bool alive;')
    text = replace_once(text, 'fresh->cgroup=source->cgroup;break;',
                        'fresh->cgroup=source->cgroup;fresh->oom_score=source->oom_score;\n'
                        '                fresh->oom_floor=source->oom_floor;break;')
    edits[path] = (before, text.encode() + b'\n' + (HERE / 'service_boot/oom_policy.inc').read_bytes())

    path = root / 'bsd/kern/kern_fork.c'
    before, data = edits[path]
    anchor = '\t/* make child visible */\n\tpinsertchild(parent_proc, child_proc, in_exec);'
    text = replace_once(data.decode(), anchor,
                        '#if CONFIG_MEMORYSTATUS\n'
                        '\textern void rd_linux_oom_prepare_child(proc_t);\n'
                        '\trd_linux_oom_prepare_child(child_proc);\n'
                        '#endif\n' + anchor)
    edits[path] = (before, text.encode())

    path = root / 'bsd/vfs/vfs_syscalls.c'
    before, data = edits[path]
    text = replace_once(data.decode(), 'RD_RT_RANDOM,RD_RT_BOOT_ID,RD_RT_UUID,',
                        'RD_RT_RANDOM,RD_RT_BOOT_ID,RD_RT_UUID,RD_RT_OOM_SCORE_ADJ,')
    anchor = 'static int rd_rt_default(void *args)'
    text = replace_once(text, anchor,
                        'int rd_linux_oom_score(proc_t);\n'
                        'int rd_linux_oom_set_current(proc_t,int,bool);\n'
                        + (HERE / 'service_boot/oom_vfs.inc').read_text() + '\n' + anchor)
    text = replace_once(text, '    return (ap->a_mode&FWRITE)?',
                        '    if(node->key==RD_RT_OOM_SCORE_ADJ&&(ap->a_mode&FWRITE))\n'
                        '        return rd_rt_oom_writer(node,ap->a_context);\n'
                        '    return (ap->a_mode&FWRITE)?')
    text = replace_once(text, '!(parent->fs->sysfs&&ap->a_cnp->cn_nameiop==CREATE))return EROFS;',
                        '!(ap->a_cnp->cn_nameiop==CREATE&&(parent->fs->sysfs||\n'
                        '          (parent->key==RD_RT_PROCESS&&rd_rt_name(ap->a_cnp,"oom_score_adj")))))return EROFS;')
    text = replace_once(text, 'else if(rd_rt_name(ap->a_cnp,"stat"))key=RD_RT_STAT;',
                        'else if(rd_rt_name(ap->a_cnp,"stat"))key=RD_RT_STAT;\n'
                        '        else if(rd_rt_name(ap->a_cnp,"oom_score_adj"))key=RD_RT_OOM_SCORE_ADJ;')
    text = replace_once(text, '{"mountinfo",RD_RT_MOUNTINFO},{"mounts",RD_RT_MOUNTS},{"fd",RD_RT_FD_DIR}',
                        '{"mountinfo",RD_RT_MOUNTINFO},{"mounts",RD_RT_MOUNTS},{"fd",RD_RT_FD_DIR},\n'
                        '            {"oom_score_adj",RD_RT_OOM_SCORE_ADJ}')
    text = replace_once(text, '    }else if(node->key==RD_RT_STAT){',
                        '    }else if(node->key==RD_RT_OOM_SCORE_ADJ){\n'
                        '        length=snprintf(text,4096,"%d\\n",rd_linux_oom_score(target));\n'
                        '    }else if(node->key==RD_RT_STAT){')
    text = replace_once(text, 'node->mode=node->type==VDIR?0555:node->type==VLNK?0777:0444;',
                        'node->mode=node->type==VDIR?0555:node->type==VLNK?0777:key==RD_RT_OOM_SCORE_ADJ?0644:0444;')
    text = replace_once(text, '{&vnop_read_desc,(rd_rt_vop_fn)rd_rt_read},',
                        '{&vnop_read_desc,(rd_rt_vop_fn)rd_rt_read},\n'
                        '    {&vnop_write_desc,(rd_rt_vop_fn)rd_rt_write},{&vnop_setattr_desc,(rd_rt_vop_fn)rd_rt_setattr},')
    edits[path] = (before, text.encode())
    return edits
