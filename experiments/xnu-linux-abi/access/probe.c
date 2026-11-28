/* Linux faccessat2 contract, including real/effective credential selection. */
typedef unsigned long U;
static long sc(U n,U a,U b,U c,U d,U e)
{register U x0 __asm__("x0")=a,x1 __asm__("x1")=b,x2 __asm__("x2")=c,x3 __asm__("x3")=d,x4 __asm__("x4")=e,x5 __asm__("x5")=0,x8 __asm__("x8")=n;
 __asm__ volatile("svc #0":"+r"(x0):"r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x5),"r"(x8):"memory","cc");return (long)x0;}
#define S(n,a,b,c,d,e) sc(n,(U)(a),(U)(b),(U)(c),(U)(d),(U)(e))
#define CHECK(e) do{if(!(e)){static const char m[]="ACCESS_CHECK " #e "\n";S(64,2,m,sizeof(m)-1,0,0);return 201;}}while(0)
struct timestamp { long sec, nsec; };
struct statx_time { long sec; unsigned nsec, reserved; };
struct statx_times {
    char prefix[64];
    struct statx_time atime, btime, ctime, mtime;
    char suffix[128];
};
_Static_assert(sizeof(struct statx_times) == 256, "Linux statx record size");

static int verify_durable_metadata(void)
{
    const char *file = "durable";
    const struct timestamp initial[2] = {{1700000000, 123456789}, {1700000001, 987654321}};
    const struct timestamp update[2] = {{0, 0x3ffffffe}, {1700000010, 12345}};
    const struct timestamp omit[2] = {{0, 0x3ffffffe}, {0, 0x3ffffffe}};
    const struct timestamp invalid[2] = {{0, 1000000000}, {0, 0}};
    struct statx_times st;
    long fd = S(56, 3, file, 0x80002, 0, 0);
    CHECK(fd >= 0);
    CHECK(S(64, fd, "x", 1, 0, 0) == 1);
    CHECK(S(83, fd, 0, 0, 0, 0) == 0 && S(82, fd, 0, 0, 0, 0) == 0);
    CHECK(S(82, 3, 0, 0, 0, 0) == 0 && S(83, -1, 0, 0, 0, 0) == -9);
    CHECK(S(88, 3, file, initial, 0, 0) == 0);
    CHECK(S(291, 3, file, 0, 0x7ff, &st) == 0);
    CHECK(st.atime.sec == initial[0].sec && st.atime.nsec == initial[0].nsec);
    CHECK(st.mtime.sec == initial[1].sec && st.mtime.nsec == initial[1].nsec);
    CHECK(S(88, fd, 0, update, 0, 0) == 0);
    CHECK(S(291, fd, "", 0x1000, 0x7ff, &st) == 0);
    CHECK(st.atime.sec == initial[0].sec && st.atime.nsec == initial[0].nsec);
    CHECK(st.mtime.sec == update[1].sec && st.mtime.nsec == update[1].nsec);
    CHECK(S(88, -1, (void *)1, omit, 0, 0) == 0);
    CHECK(S(88, fd, 0, invalid, 0, 0) == -22 && S(88, fd, 0, update, 0x100, 0) == -22);
    long pathfd = S(56, 3, file, 0x280000, 0, 0);
    CHECK(pathfd >= 0);
    CHECK(S(82, pathfd, 0, 0, 0, 0) == -9);
    CHECK(S(88, pathfd, "", initial, 0x1000, 0) == 0);
    CHECK(S(88, 3, "dangling", initial, 0x100, 0) == 0);
    CHECK(S(88, 3, "dangling", initial, 0, 0) == -2);
    CHECK(S(57, pathfd, 0, 0, 0, 0) == 0 && S(57, fd, 0, 0, 0, 0) == 0);
    return 0;
}

int access_main(void)
{
 CHECK(S(174,0,0,0,0,0)==65534&&S(175,0,0,0,0,0)==0);
 CHECK(S(439,3,"secret",8,0,0)==-22&&S(439,3,"secret",0,1,0)==-22);
 CHECK(S(439,3,"secret",4,0,0)==-13&&S(439,3,"secret",4,0x200,0)==0);
 long execute=S(439,3,"secret",1,0x200,0);
 if(execute!=-13){char text[]="ACCESS_EXEC_RESULT=+000\n";long value=execute;if(value<0){text[19]='-';value=-value;}text[20]='0'+value/100%10;text[21]='0'+value/10%10;text[22]='0'+value%10;S(64,2,text,sizeof(text)-1,0,0);}
 CHECK(execute==-13);
 CHECK(S(439,3,"executable",1,0,0)==0&&S(439,3,"executable",4,0,0)==-13);
 CHECK(S(439,3,"dangling",0,0,0)==-2&&S(439,3,"dangling",0,0x100,0)==0);
 CHECK(S(439,3,"blocked/leaf",0,0,0)==-13&&S(439,3,"blocked/leaf",0,0x200,0)==0);
 long held=S(56,3,"secret",0x280000,0,0);CHECK(held>=0);
 CHECK(S(439,held,"",0,0x1000,0)==0&&S(439,held,"",4,0x1000,0)==-13);
 CHECK(S(439,held,"",4,0x1200,0)==0&&S(439,held,"",1,0x1200,0)==-13);
 CHECK(S(439,held,"",0,0,0)==-2&&S(439,-1,"",0,0x1000,0)==-9);
 CHECK(S(439,held,(void *)1,0,0x1000,0)==-14);
 CHECK(S(439,-100,"",1,0x1000,0)==0&&S(439,-100,".",1,0,0)==0);
 CHECK(S(35,3,"secret",0,0,0)==0&&S(439,held,"",0,0x1000,0)==0&&S(439,held,"",4,0x1200,0)==0);
 CHECK(S(57,held,0,0,0,0)==0&&S(439,held,"",0,0x1000,0)==-9);
 CHECK(verify_durable_metadata()==0);
 static const char pass[]="LINUX_FACCESSAT2_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global _start\n_start:\nbl access_main\nmov x8,#94\nsvc #0\nb .\n");
