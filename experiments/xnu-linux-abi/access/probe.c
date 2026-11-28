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
    char prefix[28];
    unsigned short mode;
    char remaining_header[34];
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

static int verify_node_creation(void)
{
    struct statx_times st;
    CHECK(S(33, 3, "fifo", 0010600, 0, 0) == 0);
    CHECK(S(33, 3, "fifo", 0010600, 0, 0) == -17);
    CHECK(S(291, 3, "fifo", 0, 0x7ff, &st) == 0 && (st.mode & 0170777) == 0010600);
    long fd = S(56, 3, "fifo", 0x80802, 0, 0);
    CHECK(fd >= 0);
    long ep = S(20, 0x80000, 0, 0, 0, 0);
    CHECK(ep >= 0);
    struct { unsigned events, padding; U data; } event = {1, 0, 0x1147};
    CHECK(S(21, ep, 1, fd, &event, 0) == 0);
    CHECK(S(22, ep, &event, 1, 0, 0) == 0);
    char byte = 0;
    CHECK(S(64, fd, "f", 1, 0, 0) == 1);
    CHECK(S(22, ep, &event, 1, 1000, 0) == 1 && event.events == 1 && event.data == 0x1147);
    CHECK(S(63, fd, &byte, 1, 0, 0) == 1 && byte == 'f');
    CHECK(S(22, ep, &event, 1, 0, 0) == 0 && S(57, ep, 0, 0, 0, 0) == 0);
    CHECK(S(57, fd, 0, 0, 0, 0) == 0);
    CHECK(S(33, 3, "node-file", 0600, 0, 0) == 0);
    CHECK(S(291, 3, "node-file", 0, 0x7ff, &st) == 0 && (st.mode & 0170777) == 0100600);
    CHECK(S(33, 3, "node-socket", 0140600, 0, 0) == 0);
    CHECK(S(291, 3, "node-socket", 0, 0x7ff, &st) == 0 && (st.mode & 0170777) == 0140600);
    CHECK(S(33, 3, "bad-mode", 0120600, 0, 0) == -22);
    CHECK(S(33, 3, "not-a-directory", 0040600, 0, 0) == -1);
    CHECK(S(33, -1, "node-invalid", 0010600, 0, 0) == -9);
    return 0;
}

struct file_lock { short type, whence; int padding; long start, length; int pid, trailing; };
_Static_assert(sizeof(struct file_lock) == 32, "Linux arm64 flock layout");

static int verify_record_locks(void)
{
    long owner = S(56, 3, "durable", 0x80002, 0, 0);
    long other = S(56, 3, "durable", 0x80002, 0, 0);
    CHECK(owner >= 0 && other >= 0);
    struct file_lock lock = {.type = 1, .start = 8, .length = 16};
    CHECK(S(25, owner, 37, &lock, 0, 0) == 0);
    CHECK(S(25, other, 37, &lock, 0, 0) == -11);
    CHECK(S(25, other, 36, &lock, 0, 0) == 0 && lock.type == 1 && lock.pid == -1);
    CHECK(lock.start == 8 && lock.length == 16);
    lock.type = 2;
    lock.pid = 0;
    CHECK(S(25, owner, 37, &lock, 0, 0) == 0);
    lock.type = 1;
    CHECK(S(25, other, 36, &lock, 0, 0) == 0 && lock.type == 2);
    CHECK(S(25, other, 5, &lock, 0, 0) == -22);
    lock.type = 1;
    CHECK(S(25, owner, 7, &lock, 0, 0) == 0);
    CHECK(S(25, other, 5, &lock, 0, 0) == 0 && lock.type == 2);
    lock.type = 2;
    CHECK(S(25, owner, 6, &lock, 0, 0) == 0);
    long pathfd = S(56, 3, "durable", 0x280000, 0, 0);
    CHECK(pathfd >= 0 && S(25, pathfd, 6, &lock, 0, 0) == -9);
    CHECK(S(57, pathfd, 0, 0, 0, 0) == 0);
    CHECK(S(57, owner, 0, 0, 0, 0) == 0 && S(57, other, 0, 0, 0, 0) == 0);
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
 CHECK(verify_node_creation()==0);
 CHECK(verify_record_locks()==0);
 static const char pass[]="LINUX_FACCESSAT2_PASS\n";CHECK(S(64,1,pass,sizeof(pass)-1,0,0)==sizeof(pass)-1);return 0;
}
__asm__(".text\n.global _start\n_start:\nbl access_main\nmov x8,#94\nsvc #0\nb .\n");
