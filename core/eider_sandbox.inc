// eider_sandbox: the runtime capability sandbox (#84; docs/design/runtime-sandbox.md). Part of
// eider_core.c (included there, as eider_prof.c is part of eider_rt.c).
//
// A program built with `eiderc build --sandbox` calls ec_sandbox(caps) from its generated C
// `main`, before the runtime starts anything: caps is the capability set of the Eider `main`
// (bit i is capability i of the compiler's list, EC_CAP_* below) and bit 16 says the program has
// unmanaged code outside core. On Linux (x86-64, AArch64) the process then gets
//   - a seccomp-bpf filter over the system calls, built here from the table below, and
//   - a Landlock domain for the file system and (ABI 4+) TCP, where `fs` or `net` is missing.
// Nothing here runs in a program built without the flag: ec_sandbox is then never called.
// EIDER_SANDBOX=off in the environment turns it off, =strict refuses to start when a layer the
// capability set calls for cannot be applied, =report says on stderr what was applied.
//
// Raw system calls only (no libseccomp, no liblandlock), and numbers written out per
// architecture, so the file builds against any C library's headers; tests/core/run.sh checks the
// numbers against <sys/syscall.h> of every target it can compile for.

#define EC_CAP_IO 1u
#define EC_CAP_CLOCK 2u
#define EC_CAP_FS 4u
#define EC_CAP_NET 8u
#define EC_CAP_THREADS 16u
#define EC_CAP_FFI 32u
#define EC_CAP_SYSADMIN 512u
#define EC_CAP_UNMANAGED 65536u /* unmanaged code outside core (the compiler's finding, not a capability) */

/* ec_sandbox_state bits */
#define EC_SB_SECCOMP 1 /* a seccomp filter is installed */
#define EC_SB_COARSE 2 /* ... a deny-list (unmanaged code or child processes), not an allow-list */
#define EC_SB_CHILDREN 4 /* ... whose refusals are EPERM, since child processes inherit it */
#define EC_SB_LANDLOCK 8 /* a Landlock domain is in force; its ABI is state >> 8 */
#define EC_SB_OFF 16 /* asked for and turned off (EIDER_SANDBOX=off) */
#define EC_SB_NOTHING 32 /* asked for, and the capability set leaves nothing to enforce */

static int sb_state;

/* What ec_sandbox did in this process (EC_SB_* bits, the Landlock ABI above bit 8); 0 when it
   was never called. */
EC_FN(int64_t, ec_sandbox_state, (void)) { return sb_state; }

#if defined(__linux__) && (defined(__x86_64__) || defined(__aarch64__))
/* as for the netlink code in eider_core.c: the kernel's header when it is there, else the same ABI written out */
#if !defined(EI_NO_LINUX_HEADERS) && defined(__has_include) && __has_include(<linux/filter.h>)
#include <linux/filter.h>
#else
struct sock_filter {
  uint16_t code;
  uint8_t jt, jf;
  uint32_t k;
};
struct sock_fprog {
  unsigned short len;
  struct sock_filter *filter;
};
#define BPF_LD 0x00
#define BPF_JMP 0x05
#define BPF_RET 0x06
#define BPF_W 0x00
#define BPF_ABS 0x20
#define BPF_JEQ 0x10
#define BPF_JGE 0x30
#define BPF_JSET 0x40
#define BPF_K 0x00
#endif
#if !defined(SECCOMP_MODE_FILTER)
#define SECCOMP_MODE_FILTER 2
#endif
#include <stdbool.h>
#include <sys/prctl.h>

/* the kernel's constants, by value: older headers lack the newer ones */
#define SB_RET_KILL_PROCESS 0x80000000u
#define SB_RET_TRAP 0x00030000u
#define SB_RET_ERRNO 0x00050000u
#define SB_RET_ALLOW 0x7fff0000u
#define SB_SET_MODE_FILTER 1
#define SB_FLAG_TSYNC 1
#define SB_PR_SET_NO_NEW_PRIVS 38
#define SB_PR_SET_SECCOMP 22
#if defined(__x86_64__)
#define SB_ARCH 0xc000003eu /* AUDIT_ARCH_X86_64 */
#define SB_NR(x86, a64) (x86)
#define SB_NR_SECCOMP 317
#else
#define SB_ARCH 0xc00000b7u /* AUDIT_ARCH_AARCH64 */
#define SB_NR(x86, a64) (a64)
#define SB_NR_SECCOMP 277
#endif
#define SB_NR_LL_CREATE 444
#define SB_NR_LL_ADD 445
#define SB_NR_LL_RESTRICT 446

/* The groups of the table: who may make the call. */
enum {
  G_NONE,  /* not in the table: refused by an allow-list, let through by a deny-list */
  G_BASE,  /* always: what the runtime and the C library need whatever `main` declares */
  G_FS,    /* `fs` */
  G_FSRO,  /* `fs`, `net` or `sysadmin` (looking at a path: the resolver reads its configuration); refused with EACCES */
  G_URING, /* `fs` and `net`: io_uring's operations are not seen by seccomp */
  G_NET,   /* `net` */
  G_SOCK,  /* `net` or `sysadmin` (a netlink socket is a socket) */
  G_PROC,  /* `io`, `fs` and `net`: another process (what std/proc and std/child need) */
  G_ADMIN, /* `sysadmin` */
  G_ARG,   /* decided by an argument, in sb_special */
  G_ARCH,  /* (a reason only) a system call of another ABI */
  G_IOCTL  /* (a reason only) an ioctl request outside the few a program without fs, net and sysadmin has */
};

typedef struct {
  const char *name;
  int nr; /* this architecture's number, -1 if it has none */
  int group;
} sb_call;

/* S(name, x86-64 number, AArch64 number, group). The most frequent calls first: the filter is a
   chain of comparisons in this order. */
#define S(name, x86, a64, group) {#name, SB_NR(x86, a64), group},
static const sb_call sb_calls[] = {
  S(futex, 202, 98, G_BASE)
  S(read, 0, 63, G_BASE)
  S(write, 1, 64, G_BASE)
  S(epoll_wait, 232, -1, G_BASE)
  S(epoll_pwait, 281, 22, G_BASE)
  S(epoll_pwait2, 441, 441, G_BASE)
  S(epoll_ctl, 233, 21, G_BASE)
  S(clock_gettime, 228, 113, G_BASE)
  S(mmap, 9, 222, G_BASE)
  S(munmap, 11, 215, G_BASE)
  S(mprotect, 10, 226, G_BASE)
  S(madvise, 28, 233, G_BASE)
  S(close, 3, 57, G_BASE)
  S(sendto, 44, 206, G_SOCK)
  S(recvfrom, 45, 207, G_SOCK)
  S(accept4, 288, 242, G_NET)
  S(pread64, 17, 67, G_BASE)
  S(pwrite64, 18, 68, G_BASE)
  S(preadv2, 327, 286, G_BASE)
  S(pwritev2, 328, 287, G_BASE)
  S(openat, 257, 56, G_ARG)
  S(newfstatat, 262, 79, G_ARG)
  S(fstat, 5, 80, G_BASE)
  S(clone, 56, 220, G_ARG)
  S(clone3, 435, 435, G_ARG)
  S(ioctl, 16, 29, G_ARG)
  S(io_uring_enter, 426, 426, G_URING)
  S(io_uring_setup, 425, 425, G_ARG)
  S(io_uring_register, 427, 427, G_URING)
  /* memory */
  S(brk, 12, 214, G_BASE)
  S(mremap, 25, 216, G_BASE)
  S(msync, 26, 227, G_BASE)
  S(mincore, 27, 232, G_BASE)
  S(membarrier, 324, 283, G_BASE)
  /* threads: starting one is clone with CLONE_THREAD (sb_special) */
  S(set_robust_list, 273, 99, G_BASE)
  S(get_robust_list, 274, 100, G_BASE)
  S(set_tid_address, 218, 96, G_BASE)
  S(rseq, 334, 293, G_BASE)
  S(futex_waitv, 449, 449, G_BASE)
  S(futex_wake, 454, 454, G_BASE)
  S(futex_wait, 455, 455, G_BASE)
  S(futex_requeue, 456, 456, G_BASE)
  S(sched_yield, 24, 124, G_BASE)
  S(sched_getaffinity, 204, 123, G_BASE)
  S(sched_getparam, 143, 121, G_BASE)
  S(sched_getscheduler, 145, 120, G_BASE)
  S(sched_get_priority_max, 146, 125, G_BASE)
  S(sched_get_priority_min, 147, 126, G_BASE)
  S(getcpu, 309, 168, G_BASE)
  S(arch_prctl, 158, -1, G_BASE)
  S(prctl, 157, 167, G_ARG)
  S(exit, 60, 93, G_BASE)
  S(exit_group, 231, 94, G_BASE)
  S(restart_syscall, 219, 128, G_BASE)
  /* signals: to this process's own threads only (tgkill in sb_special) */
  S(rt_sigaction, 13, 134, G_ARG)
  S(rt_sigprocmask, 14, 135, G_BASE)
  S(rt_sigreturn, 15, 139, G_BASE)
  S(rt_sigpending, 127, 136, G_BASE)
  S(rt_sigtimedwait, 128, 137, G_BASE)
  S(rt_sigsuspend, 130, 133, G_BASE)
  S(sigaltstack, 131, 132, G_BASE)
  S(tgkill, 234, 131, G_ARG)
  S(signalfd, 282, -1, G_BASE)
  S(signalfd4, 289, 74, G_BASE)
  /* time: reading the clock is the vDSO's and never reaches the filter anyway */
  S(clock_getres, 229, 114, G_BASE)
  S(clock_nanosleep, 230, 115, G_BASE)
  S(nanosleep, 35, 101, G_BASE)
  S(gettimeofday, 96, 169, G_BASE)
  S(time, 201, -1, G_BASE)
  S(getitimer, 36, 102, G_BASE)
  S(setitimer, 38, 103, G_BASE)
  S(alarm, 37, -1, G_BASE)
  S(pause, 34, -1, G_BASE)
  S(timer_create, 222, 107, G_BASE)
  S(timer_settime, 223, 110, G_BASE)
  S(timer_gettime, 224, 108, G_BASE)
  S(timer_getoverrun, 225, 109, G_BASE)
  S(timer_delete, 226, 111, G_BASE)
  S(timerfd_create, 283, 85, G_BASE)
  S(timerfd_settime, 286, 86, G_BASE)
  S(timerfd_gettime, 287, 87, G_BASE)
  /* descriptors that are already open, pipes, readiness */
  S(readv, 19, 65, G_BASE)
  S(writev, 20, 66, G_BASE)
  S(preadv, 295, 69, G_BASE)
  S(pwritev, 296, 70, G_BASE)
  S(lseek, 8, 62, G_BASE)
  S(dup, 32, 23, G_BASE)
  S(dup2, 33, -1, G_BASE)
  S(dup3, 292, 24, G_BASE)
  S(fcntl, 72, 25, G_BASE)
  S(close_range, 436, 436, G_BASE)
  S(pipe, 22, -1, G_BASE)
  S(pipe2, 293, 59, G_BASE)
  S(poll, 7, -1, G_BASE)
  S(ppoll, 271, 73, G_BASE)
  S(select, 23, -1, G_BASE)
  S(pselect6, 270, 72, G_BASE)
  S(epoll_create, 213, -1, G_BASE)
  S(epoll_create1, 291, 20, G_BASE)
  S(eventfd, 284, -1, G_BASE)
  S(eventfd2, 290, 19, G_BASE)
  S(statx, 332, 291, G_ARG)
  /* what the process is */
  S(getpid, 39, 172, G_BASE)
  S(gettid, 186, 178, G_BASE)
  S(getppid, 110, 173, G_BASE)
  S(getuid, 102, 174, G_BASE)
  S(geteuid, 107, 175, G_BASE)
  S(getgid, 104, 176, G_BASE)
  S(getegid, 108, 177, G_BASE)
  S(getresuid, 118, 148, G_BASE)
  S(getresgid, 120, 150, G_BASE)
  S(getgroups, 115, 158, G_BASE)
  S(uname, 63, 160, G_BASE)
  S(sysinfo, 99, 179, G_BASE)
  S(getrlimit, 97, 163, G_BASE)
  S(prlimit64, 302, 261, G_ARG)
  S(getrusage, 98, 165, G_BASE)
  S(times, 100, 153, G_BASE)
  S(getrandom, 318, 278, G_BASE)
  /* narrowing further is always allowed */
  S(seccomp, 317, 277, G_BASE)
  S(landlock_create_ruleset, 444, 444, G_BASE)
  S(landlock_add_rule, 445, 445, G_BASE)
  S(landlock_restrict_self, 446, 446, G_BASE)
  /* fs: paths */
  S(open, 2, -1, G_ARG)
  S(openat2, 437, 437, G_ARG)
  S(creat, 85, -1, G_FS)
  S(stat, 4, -1, G_FSRO)
  S(lstat, 6, -1, G_FSRO)
  S(access, 21, -1, G_FSRO)
  S(faccessat, 269, 48, G_FSRO)
  S(faccessat2, 439, 439, G_FSRO)
  S(readlink, 89, -1, G_FSRO)
  S(readlinkat, 267, 78, G_FSRO)
  S(getdents, 78, -1, G_FSRO)
  S(getdents64, 217, 61, G_FSRO)
  S(getcwd, 79, 17, G_FSRO)
  S(truncate, 76, 45, G_FS)
  S(mkdir, 83, -1, G_FS)
  S(mkdirat, 258, 34, G_FS)
  S(rmdir, 84, -1, G_FS)
  S(unlink, 87, -1, G_FS)
  S(unlinkat, 263, 35, G_FS)
  S(rename, 82, -1, G_FS)
  S(renameat, 264, 38, G_FS)
  S(renameat2, 316, 276, G_FS)
  S(link, 86, -1, G_FS)
  S(linkat, 265, 37, G_FS)
  S(symlink, 88, -1, G_FS)
  S(symlinkat, 266, 36, G_FS)
  S(chmod, 90, -1, G_FS)
  S(fchmodat, 268, 53, G_FS)
  S(fchmodat2, 452, 452, G_FS)
  S(chown, 92, -1, G_FS)
  S(lchown, 94, -1, G_FS)
  S(fchownat, 260, 54, G_FS)
  S(utime, 132, -1, G_FS)
  S(utimes, 235, -1, G_FS)
  S(futimesat, 261, -1, G_FS)
  S(utimensat, 280, 88, G_FS)
  S(mknod, 133, -1, G_FS)
  S(mknodat, 259, 33, G_FS)
  S(statfs, 137, 43, G_FS)
  S(chdir, 80, 49, G_FS)
  S(fchdir, 81, 50, G_FS)
  S(umask, 95, 166, G_FS)
  S(setxattr, 188, 5, G_FS)
  S(lsetxattr, 189, 6, G_FS)
  S(fsetxattr, 190, 7, G_FS)
  S(getxattr, 191, 8, G_FS)
  S(lgetxattr, 192, 9, G_FS)
  S(fgetxattr, 193, 10, G_FS)
  S(listxattr, 194, 11, G_FS)
  S(llistxattr, 195, 12, G_FS)
  S(flistxattr, 196, 13, G_FS)
  S(removexattr, 197, 14, G_FS)
  S(lremovexattr, 198, 15, G_FS)
  S(fremovexattr, 199, 16, G_FS)
  S(setxattrat, 463, 463, G_FS)
  S(getxattrat, 464, 464, G_FS)
  S(listxattrat, 465, 465, G_FS)
  S(removexattrat, 466, 466, G_FS)
  S(inotify_init, 253, -1, G_FS)
  S(inotify_init1, 294, 26, G_FS)
  S(inotify_add_watch, 254, 27, G_FS)
  S(inotify_rm_watch, 255, 28, G_FS)
  S(sync, 162, 81, G_FS)
  S(syncfs, 306, 267, G_FS)
  /* fs: what std/fs does to a descriptor (core/os.ei: fd_sync, fd_truncate, fd_chmod, fd_lock) */
  S(fsync, 74, 82, G_FS)
  S(fdatasync, 75, 83, G_FS)
  S(ftruncate, 77, 46, G_FS)
  S(fallocate, 285, 47, G_FS)
  S(fchmod, 91, 52, G_FS)
  S(fchown, 93, 55, G_FS)
  S(flock, 73, 32, G_FS)
  S(fstatfs, 138, 44, G_FS)
  /* net */
  S(socket, 41, 198, G_ARG)
  S(socketpair, 53, 199, G_NET)
  S(connect, 42, 203, G_NET)
  S(accept, 43, 202, G_NET)
  S(listen, 50, 201, G_NET)
  S(shutdown, 48, 210, G_NET)
  S(getpeername, 52, 205, G_NET)
  S(sendmmsg, 307, 269, G_NET)
  S(recvmmsg, 299, 243, G_NET)
  S(bind, 49, 200, G_SOCK)
  S(getsockname, 51, 204, G_SOCK)
  S(sendmsg, 46, 211, G_SOCK)
  S(recvmsg, 47, 212, G_SOCK)
  S(setsockopt, 54, 208, G_SOCK)
  S(getsockopt, 55, 209, G_SOCK)
  /* other processes */
  S(fork, 57, -1, G_PROC)
  S(vfork, 58, -1, G_PROC)
  S(execve, 59, 221, G_PROC)
  S(execveat, 322, 281, G_PROC)
  S(wait4, 61, 260, G_PROC)
  S(waitid, 247, 95, G_PROC)
  S(kill, 62, 129, G_PROC)
  S(tkill, 200, 130, G_PROC)
  S(rt_sigqueueinfo, 129, 138, G_PROC)
  S(rt_tgsigqueueinfo, 297, 240, G_PROC)
  S(setpgid, 109, 154, G_PROC)
  S(getpgid, 121, 155, G_PROC)
  S(getpgrp, 111, -1, G_PROC)
  S(setsid, 112, 157, G_PROC)
  S(getsid, 124, 156, G_PROC)
  S(pidfd_open, 434, 434, G_PROC)
  S(pidfd_send_signal, 424, 424, G_PROC)
  S(pidfd_getfd, 438, 438, G_PROC)
  S(kcmp, 312, 272, G_PROC)
  S(process_madvise, 440, 440, G_PROC)
  S(process_mrelease, 448, 448, G_PROC)
  /* the system itself */
  S(mount, 165, 40, G_ADMIN)
  S(umount2, 166, 39, G_ADMIN)
  S(pivot_root, 155, 41, G_ADMIN)
  S(chroot, 161, 51, G_ADMIN)
  S(unshare, 272, 97, G_ADMIN)
  S(setns, 308, 268, G_ADMIN)
  S(open_tree, 428, 428, G_ADMIN)
  S(move_mount, 429, 429, G_ADMIN)
  S(fsopen, 430, 430, G_ADMIN)
  S(fsconfig, 431, 431, G_ADMIN)
  S(fsmount, 432, 432, G_ADMIN)
  S(fspick, 433, 433, G_ADMIN)
  S(mount_setattr, 442, 442, G_ADMIN)
  S(open_tree_attr, 467, 467, G_ADMIN)
  S(statmount, 457, 457, G_ADMIN)
  S(listmount, 458, 458, G_ADMIN)
  S(name_to_handle_at, 303, 264, G_ADMIN)
  S(open_by_handle_at, 304, 265, G_ADMIN)
  S(swapon, 167, 224, G_ADMIN)
  S(swapoff, 168, 225, G_ADMIN)
  S(reboot, 169, 142, G_ADMIN)
  S(sethostname, 170, 161, G_ADMIN)
  S(setdomainname, 171, 162, G_ADMIN)
  S(settimeofday, 164, 170, G_ADMIN)
  S(clock_settime, 227, 112, G_ADMIN)
  S(adjtimex, 159, 171, G_ADMIN)
  S(clock_adjtime, 305, 266, G_ADMIN)
  S(init_module, 175, 105, G_ADMIN)
  S(finit_module, 313, 273, G_ADMIN)
  S(delete_module, 176, 106, G_ADMIN)
  S(kexec_load, 246, 104, G_ADMIN)
  S(kexec_file_load, 320, 294, G_ADMIN)
  S(acct, 163, 89, G_ADMIN)
  S(quotactl, 179, 60, G_ADMIN)
  S(quotactl_fd, 443, 443, G_ADMIN)
  S(iopl, 172, -1, G_ADMIN)
  S(ioperm, 173, -1, G_ADMIN)
  S(syslog, 103, 116, G_ADMIN)
  S(ptrace, 101, 117, G_ADMIN)
  S(process_vm_readv, 310, 270, G_ADMIN)
  S(process_vm_writev, 311, 271, G_ADMIN)
  S(bpf, 321, 280, G_ADMIN)
  S(perf_event_open, 298, 241, G_ADMIN)
  S(userfaultfd, 323, 282, G_ADMIN)
  S(fanotify_init, 300, 262, G_ADMIN)
  S(fanotify_mark, 301, 263, G_ADMIN)
  S(setuid, 105, 146, G_ADMIN)
  S(setgid, 106, 144, G_ADMIN)
  S(setreuid, 113, 145, G_ADMIN)
  S(setregid, 114, 143, G_ADMIN)
  S(setresuid, 117, 147, G_ADMIN)
  S(setresgid, 119, 149, G_ADMIN)
  S(setfsuid, 122, 151, G_ADMIN)
  S(setfsgid, 123, 152, G_ADMIN)
  S(setgroups, 116, 159, G_ADMIN)
  S(capset, 126, 91, G_ADMIN)
  S(personality, 135, 92, G_ADMIN)
  S(add_key, 248, 217, G_ADMIN)
  S(request_key, 249, 218, G_ADMIN)
  S(keyctl, 250, 219, G_ADMIN)
  S(vhangup, 153, 58, G_ADMIN)
  S(lsm_set_self_attr, 460, 460, G_ADMIN)
};
#undef S
#define SB_NCALLS (sizeof sb_calls / sizeof sb_calls[0])

/* The ioctl requests of a program with none of fs, net and sysadmin: what stdio and the core ask
   of a descriptor (is it a terminal, how wide, how much can be read, blocking or not, close-on-exec). */
static const uint32_t sb_ioctls[] = {
  0x5401 /* TCGETS */, 0x802c542a /* TCGETS2 */, 0x5413 /* TIOCGWINSZ */, 0x541b /* FIONREAD */,
  0x5421 /* FIONBIO */, 0x5451 /* FIOCLEX */, 0x5450 /* FIONCLEX */
};
/* The prctl options of an allow-list: names, queries, and narrowing. */
static const uint32_t sb_prctls[] = {
  15 /* PR_SET_NAME */, 16 /* PR_GET_NAME */, 3 /* PR_GET_DUMPABLE */, 38 /* PR_SET_NO_NEW_PRIVS */,
  39 /* PR_GET_NO_NEW_PRIVS */, 21 /* PR_GET_SECCOMP */, 22 /* PR_SET_SECCOMP */, 0x53564d41 /* PR_SET_VMA */
};

typedef struct {
  uint32_t caps;
  bool coarse;   /* a deny-list: calls outside the table are let through */
  bool children; /* child processes are possible: refusals are EPERM */
  uint32_t pid;
} sb_cfg;

static bool sb_has(const sb_cfg *c, uint32_t cap) { return (c->caps & cap) != 0; }

static bool sb_allowed(const sb_cfg *c, int group) {
  switch (group) {
  case G_BASE: return true;
  case G_FS: return sb_has(c, EC_CAP_FS);
  case G_FSRO: return sb_has(c, EC_CAP_FS) || sb_has(c, EC_CAP_NET) || sb_has(c, EC_CAP_SYSADMIN);
  case G_URING: return sb_has(c, EC_CAP_FS) && sb_has(c, EC_CAP_NET);
  case G_NET: return sb_has(c, EC_CAP_NET);
  case G_SOCK: return sb_has(c, EC_CAP_NET) || sb_has(c, EC_CAP_SYSADMIN);
  case G_PROC: return sb_has(c, EC_CAP_IO) && sb_has(c, EC_CAP_FS) && sb_has(c, EC_CAP_NET);
  case G_ADMIN: return sb_has(c, EC_CAP_SYSADMIN);
  default: return c->coarse;
  }
}

/* What the filter returns for a call of `group`. A refusal ends the program through SIGSYS and
   sb_on_sigsys (the group travels in the low bits), except: where children inherit the filter
   it is EPERM (a child has no handler, and other programs expect EPERM of a container); looking
   at a path is EACCES, which is what the C library gets from Landlock too and what it expects
   when it probes for a file. */
static uint32_t sb_action(const sb_cfg *c, int group) {
  if (sb_allowed(c, group)) return SB_RET_ALLOW;
  if (c->children) return SB_RET_ERRNO | (uint32_t)EPERM;
  if (group == G_FSRO) return SB_RET_ERRNO | (uint32_t)EACCES;
  return SB_RET_TRAP | (uint32_t)group;
}

#define SB_MAX 2048
typedef struct {
  struct sock_filter f[SB_MAX];
  unsigned n;
  bool full;
} sb_prog;

static void sb_emit(sb_prog *p, unsigned code, unsigned jt, unsigned jf, uint32_t k) {
  if (p->n >= SB_MAX) {
    p->full = true;
    return;
  }
  p->f[p->n].code = (uint16_t)code;
  p->f[p->n].jt = (uint8_t)jt;
  p->f[p->n].jf = (uint8_t)jf;
  p->f[p->n].k = k;
  p->n++;
}
#define SB_LD (BPF_LD | BPF_W | BPF_ABS)
#define SB_JEQ (BPF_JMP | BPF_JEQ | BPF_K)
#define SB_JSET (BPF_JMP | BPF_JSET | BPF_K)
#define SB_JGE (BPF_JMP | BPF_JGE | BPF_K)
#define SB_RET (BPF_RET | BPF_K)
/* seccomp_data: nr at 0, arch at 4, args[i] at 16 + 8 * i (the low word first: both targets are
   little-endian). The arguments tested here are all `int` or flag words to the kernel, which
   reads only their low 32 bits, so the low word is the whole argument. */
#define SB_ARG(i) (16u + 8u * (unsigned)(i))

static void sb_ret(sb_prog *p, uint32_t v) { sb_emit(p, SB_RET, 0, 0, v); }
/* if (args[i] & mask) return yes; else return no; */
static void sb_if_set(sb_prog *p, int i, uint32_t mask, uint32_t yes, uint32_t no) {
  sb_emit(p, SB_LD, 0, 0, SB_ARG(i));
  sb_emit(p, SB_JSET, 0, 1, mask);
  sb_ret(p, yes);
  sb_ret(p, no);
}
/* if (args[i] == v) return yes; else return no; */
static void sb_if_eq(sb_prog *p, int i, uint32_t v, uint32_t yes, uint32_t no) {
  sb_emit(p, SB_LD, 0, 0, SB_ARG(i));
  sb_emit(p, SB_JEQ, 0, 1, v);
  sb_ret(p, yes);
  sb_ret(p, no);
}
/* if (args[i] is one of v[0..n)) return yes; else return no; */
static void sb_if_in(sb_prog *p, int i, const uint32_t *v, unsigned n, uint32_t yes, uint32_t no) {
  sb_emit(p, SB_LD, 0, 0, SB_ARG(i));
  for (unsigned k = 0; k < n; k++) sb_emit(p, SB_JEQ, n - k, 0, v[k]);
  sb_ret(p, no);
  sb_ret(p, yes);
}

#define SB_O_WRITE (1u | 2u | 0x40u | 0x200u | 0x400000u) /* O_WRONLY, O_RDWR, O_CREAT, O_TRUNC, __O_TMPFILE */

/* The calls an argument decides (G_ARG): the instructions that follow `if (nr == call)`, every
   path of which returns. */
static void sb_special(sb_prog *p, const sb_cfg *c, const char *name) {
  uint32_t allow = SB_RET_ALLOW;
  if (strcmp(name, "clone") == 0) {
    /* a thread (CLONE_THREAD) is the runtime's; anything else is a new process, and a thread in
       namespaces of its own (CLONE_NEWNS, NEWCGROUP, NEWUTS, NEWIPC, NEWUSER, NEWPID, NEWNET, NEWTIME)
       is `sysadmin`'s */
    sb_emit(p, SB_LD, 0, 0, SB_ARG(0));
    sb_emit(p, SB_JSET, 1, 0, 0x10000u);
    sb_ret(p, sb_action(c, G_PROC));
    sb_emit(p, SB_JSET, 0, 1, 0x7e020080u);
    sb_ret(p, sb_action(c, G_ADMIN));
    sb_ret(p, allow);
  } else if (strcmp(name, "clone3") == 0) {
    /* its flags are behind a pointer the filter cannot follow: "not implemented" makes the C
       library start its threads with clone */
    sb_ret(p, sb_allowed(c, G_PROC) ? allow : (SB_RET_ERRNO | (uint32_t)ENOSYS));
  } else if (strcmp(name, "io_uring_setup") == 0) {
    /* the core falls back to plain reads and writes (core/ABI.md "Async file I/O") */
    sb_ret(p, sb_allowed(c, G_URING) ? allow : (c->children ? (SB_RET_ERRNO | (uint32_t)EPERM) : (SB_RET_ERRNO | (uint32_t)ENOSYS)));
  } else if (strcmp(name, "open") == 0 || strcmp(name, "openat") == 0) {
    int flags = name[4] ? 2 : 1;
    if (sb_has(c, EC_CAP_FS) || sb_has(c, EC_CAP_SYSADMIN)) {
      /* (`sysadmin` without `fs` opens /dev/net/tun; Landlock keeps it to that) */
      sb_ret(p, allow);
    } else {
      /* reading: the resolver's files with `net` (Landlock says which), else EACCES, which the
         C library takes for an answer when it looks for a file of its own. Writing needs `fs`. */
      uint32_t rd = sb_has(c, EC_CAP_NET) ? allow : (SB_RET_ERRNO | (uint32_t)(c->children ? EPERM : EACCES));
      sb_if_set(p, flags, SB_O_WRITE, sb_action(c, G_FS), rd);
    }
  } else if (strcmp(name, "openat2") == 0) {
    sb_ret(p, sb_has(c, EC_CAP_FS) || sb_has(c, EC_CAP_SYSADMIN) ? allow : (SB_RET_ERRNO | (uint32_t)ENOSYS));
  } else if (strcmp(name, "newfstatat") == 0 || strcmp(name, "statx") == 0) {
    /* fstat is spelled newfstatat(fd, "", AT_EMPTY_PATH) by the C library */
    if (sb_allowed(c, G_FSRO)) sb_ret(p, allow);
    else sb_if_set(p, name[0] == 'n' ? 3 : 2, 0x1000u, allow, sb_action(c, G_FSRO));
  } else if (strcmp(name, "socket") == 0) {
    if (sb_has(c, EC_CAP_NET)) sb_ret(p, allow);
    else if (sb_has(c, EC_CAP_SYSADMIN)) sb_if_eq(p, 0, 16u /* AF_NETLINK */, allow, sb_action(c, G_NET));
    else sb_ret(p, sb_action(c, G_NET));
  } else if (strcmp(name, "ioctl") == 0) {
    if (sb_has(c, EC_CAP_SYSADMIN)) {
      sb_ret(p, allow);
    } else if (c->coarse || sb_has(c, EC_CAP_FS) || sb_has(c, EC_CAP_NET)) {
      /* any request but typing into the terminal the program was started from */
      static const uint32_t tty[] = {0x5412 /* TIOCSTI */, 0x541c /* TIOCLINUX */};
      sb_if_in(p, 1, tty, 2, sb_action(c, G_ADMIN), allow);
    } else {
      sb_if_in(p, 1, sb_ioctls, sizeof sb_ioctls / sizeof sb_ioctls[0], allow, sb_action(c, G_IOCTL));
    }
  } else if (strcmp(name, "prctl") == 0) {
    if (c->coarse) sb_ret(p, allow);
    else sb_if_in(p, 0, sb_prctls, sizeof sb_prctls / sizeof sb_prctls[0], allow, sb_action(c, G_NONE));
  } else if (strcmp(name, "tgkill") == 0) {
    /* a signal for a thread of this process (abort, raise, pthread_kill) */
    if (sb_allowed(c, G_PROC)) sb_ret(p, allow);
    else sb_if_eq(p, 0, c->pid, allow, sb_action(c, G_PROC));
  } else if (strcmp(name, "rt_sigaction") == 0) {
    /* the handler below stays the one for SIGSYS (31): a refusal must not be turned into a
       call that "returned" */
    if (c->children) sb_ret(p, allow);
    else sb_if_eq(p, 0, 31u, SB_RET_ERRNO | (uint32_t)EPERM, allow);
  } else if (strcmp(name, "prlimit64") == 0) {
    /* this process's limits (pid 0), not another's */
    if (sb_allowed(c, G_PROC)) sb_ret(p, allow);
    else sb_if_eq(p, 0, 0, allow, sb_action(c, G_PROC));
  } else {
    sb_ret(p, sb_action(c, G_NONE));
  }
}

static void sb_build(sb_prog *p, const sb_cfg *c) {
  p->n = 0;
  p->full = false;
  /* another ABI's calls have other numbers: none of them (on x86-64 the 32-bit entry points
     and, by number, x32) */
  sb_emit(p, SB_LD, 0, 0, 4);
  sb_emit(p, SB_JEQ, 1, 0, SB_ARCH);
  sb_ret(p, c->children ? (SB_RET_ERRNO | (uint32_t)EPERM) : (SB_RET_TRAP | (uint32_t)G_ARCH));
  sb_emit(p, SB_LD, 0, 0, 0);
#if defined(__x86_64__)
  sb_emit(p, SB_JGE, 0, 1, 0x40000000u);
  sb_ret(p, c->children ? (SB_RET_ERRNO | (uint32_t)EPERM) : (SB_RET_TRAP | (uint32_t)G_ARCH));
#endif
  for (size_t i = 0; i < SB_NCALLS; i++) {
    const sb_call *s = &sb_calls[i];
    if (s->nr < 0) continue;
    unsigned at = p->n;
    sb_emit(p, SB_JEQ, 0, 0, (uint32_t)s->nr);
    if (s->group == G_ARG) sb_special(p, c, s->name);
    else sb_ret(p, sb_action(c, s->group));
    if (!p->full) p->f[at].jf = (uint8_t)(p->n - at - 1);
  }
  sb_ret(p, sb_action(c, G_NONE));
}

// ---- the refusal: SIGSYS

static size_t sb_put(char *b, size_t n, const char *s) {
  while (*s && n < 255) b[n++] = *s++;
  return n;
}

/* A refused system call: one line on stderr and exit 101, like a trap (it cannot be contained:
   the process is in a state its author did not write). Only async-signal-safe calls, and what
   `print` buffered is flushed only if no thread is inside stdio. */
static void sb_on_sigsys(int sig, siginfo_t *si, void *uc) {
  (void)uc;
  if (si->si_code != 1 /* SYS_SECCOMP */) {
    /* sent by someone (kill -SYS). The default action would end the process; the handler cannot
       be taken off again (the filter refuses that), so end it here, with the shell's code for
       a process a signal ended */
    _exit(128 + sig);
  }
  int nr = si->si_syscall;
  int group = si->si_errno;
  const char *name = NULL;
  for (size_t i = 0; i < SB_NCALLS; i++)
    if (sb_calls[i].nr == nr) name = sb_calls[i].name;
  char b[256];
  size_t n = sb_put(b, 0, "eider: runtime error: sandbox: system call ");
  if (name && group != G_ARCH) {
    n = sb_put(b, n, name);
  } else {
    char d[16];
    int k = 0;
    unsigned v = (unsigned)nr;
    do d[k++] = (char)('0' + v % 10); while ((v /= 10) > 0);
    while (k > 0 && n < 255) b[n++] = d[--k];
  }
  const char *why;
  switch (group) {
  case G_FS: why = " needs capability `fs`, which `main` does not declare"; break;
  case G_URING: why = " needs capabilities `fs` and `net`, which `main` does not declare"; break;
  case G_NET: case G_SOCK: why = " needs capability `net`, which `main` does not declare"; break;
  case G_PROC: why = " reaches another process, which needs capabilities `io`, `fs` and `net` of `main`"; break;
  case G_ADMIN: why = " needs capability `sysadmin`, which `main` does not declare"; break;
  case G_ARCH: why = " is of another ABI than the program's"; break;
  case G_IOCTL: why = " with this request needs capability `fs`, `net` or `sysadmin`, none of which `main` declares"; break;
  default: why = " is not on the sandbox's list (EIDER_SANDBOX=off turns the sandbox off)"; break;
  }
  n = sb_put(b, n, why);
  b[n++] = '\n';
  if (ftrylockfile(stdout) == 0) {
    fflush(stdout);
    funlockfile(stdout);
  }
  size_t done = 0;
  while (done < n) {
    ssize_t w = write(2, b + done, n - done);
    if (w <= 0) break;
    done += (size_t)w;
  }
  _exit(101);
}

// ---- Landlock

#define LL_FS_EXECUTE (1ull << 0)
#define LL_FS_WRITE_FILE (1ull << 1)
#define LL_FS_READ_FILE (1ull << 2)
#define LL_FS_READ_DIR (1ull << 3)
#define LL_FS_ABI1 ((1ull << 13) - 1) /* ... REMOVE_*, MAKE_* */
#define LL_FS_REFER (1ull << 13) /* ABI 2 */
#define LL_FS_TRUNCATE (1ull << 14) /* ABI 3 */
#define LL_FS_IOCTL_DEV (1ull << 15) /* ABI 5 */
#define LL_NET_TCP (1ull | 2ull) /* ABI 4: BIND_TCP, CONNECT_TCP */
#define LL_SCOPE_ABSTRACT_UNIX (1ull << 0) /* ABI 6 */
#define LL_SCOPE_SIGNAL (1ull << 1) /* ABI 6 */

/* The Landlock ABI of the running kernel, 0 if it has none (or the LSM is not enabled). */
static int ll_abi(void) {
  long v = syscall(SB_NR_LL_CREATE, NULL, (size_t)0, 1u /* LANDLOCK_CREATE_RULESET_VERSION */);
  return v < 0 ? 0 : (int)v;
}

/* Allow `access` beneath `path` (a missing path is no rule; rights that only directories have
   are left out for a file, which the kernel would refuse). */
static void ll_allow(int rs, const char *path, uint64_t access) {
  int fd = open(path, O_PATH | O_CLOEXEC);
  if (fd < 0) return;
  struct stat st;
  if (fstat(fd, &st) == 0) {
    if (!S_ISDIR(st.st_mode)) access &= LL_FS_EXECUTE | LL_FS_WRITE_FILE | LL_FS_READ_FILE | LL_FS_TRUNCATE | LL_FS_IOCTL_DEV;
    /* struct landlock_path_beneath_attr is packed: u64 allowed_access, s32 parent_fd */
    unsigned char attr[12];
    int32_t pfd = fd;
    memcpy(attr, &access, 8);
    memcpy(attr + 8, &pfd, 4);
    if (access) syscall(SB_NR_LL_ADD, rs, 1 /* LANDLOCK_RULE_PATH_BENEATH */, attr, 0u);
  }
  close(fd);
}

/* What a program with `net` and no `fs` may read: the name resolver's configuration and the
   libraries it loads (the C library opens them inside getaddrinfo). Directories, since the files
   are replaced by renaming and a rule on a file would go with the old one. */
static const char *const ll_resolver[] = {
  "/etc", "/lib", "/lib64", "/usr/lib", "/usr/lib64", "/usr/share/zoneinfo",
  "/run/systemd/resolve", "/run/resolvconf", "/run/NetworkManager", "/run/nscd", "/var/run/nscd", "/var/db",
};

/* Restricts this thread (and the threads and processes it starts) with Landlock where `fs` or
   `net` is missing. Returns the ABI used, 0 when there is none or nothing to restrict, -1 when a
   step failed. */
static int ll_apply(const sb_cfg *c, int abi) {
  bool fs = sb_has(c, EC_CAP_FS), net = sb_has(c, EC_CAP_NET);
  if (abi <= 0 || (fs && net)) return 0;
  uint64_t all_fs = LL_FS_ABI1;
  if (abi >= 2) all_fs |= LL_FS_REFER;
  if (abi >= 3) all_fs |= LL_FS_TRUNCATE;
  if (abi >= 5) all_fs |= LL_FS_IOCTL_DEV;
  /* struct landlock_ruleset_attr: handled_access_fs, handled_access_net (ABI 4), scoped (ABI 6);
     a kernel that knows fewer members accepts the longer struct while the rest is zero */
  uint64_t attr[3] = {0, 0, 0};
  if (!fs) attr[0] = all_fs;
  if (!net && abi >= 4) attr[1] = LL_NET_TCP;
  if (abi >= 6) {
    if (!net) attr[2] |= LL_SCOPE_ABSTRACT_UNIX;
    if (!sb_allowed(c, G_PROC)) attr[2] |= LL_SCOPE_SIGNAL;
  }
  if (!attr[0] && !attr[1] && !attr[2]) return 0;
  int rs = (int)syscall(SB_NR_LL_CREATE, attr, sizeof attr, 0u);
  if (rs < 0) return -1;
  if (!fs) {
    uint64_t rd = LL_FS_READ_FILE | LL_FS_READ_DIR;
    if (net)
      for (size_t i = 0; i < sizeof ll_resolver / sizeof ll_resolver[0]; i++) ll_allow(rs, ll_resolver[i], rd);
    if (sb_has(c, EC_CAP_SYSADMIN)) ll_allow(rs, "/dev/net/tun", (LL_FS_READ_FILE | LL_FS_WRITE_FILE | LL_FS_IOCTL_DEV) & all_fs);
  }
  long r = syscall(SB_NR_LL_RESTRICT, rs, 0u);
  close(rs);
  return r == 0 ? abi : -1;
}

// ---- the entry

static void sb_fail(const char *what, int err) {
  fprintf(stderr, "eider: sandbox: cannot apply %s (%s); EIDER_SANDBOX=strict asks for it\n", what, strerror(err));
  exit(101);
}

static void sb_report(const sb_cfg *c) {
  static const char *const names[] = {"io", "clock", "fs", "net", "threads", "ffi", "python", "js", "wasm", "sysadmin"};
  fputs("eider: sandbox: seccomp ", stderr);
  if (!(sb_state & EC_SB_SECCOMP)) fputs(sb_state & EC_SB_NOTHING ? "not needed" : "not applied", stderr);
  else fputs(sb_state & EC_SB_CHILDREN ? "deny-list (EPERM)" : sb_state & EC_SB_COARSE ? "deny-list" : "allow-list", stderr);
  if (sb_state & EC_SB_LANDLOCK) fprintf(stderr, ", landlock abi %d", sb_state >> 8);
  else fputs(sb_has(c, EC_CAP_FS) && sb_has(c, EC_CAP_NET) ? ", landlock not needed" : ", landlock not applied", stderr);
  fputs(", capabilities", stderr);
  for (unsigned i = 0; i < 10; i++)
    if (c->caps & (1u << i)) fprintf(stderr, " %s", names[i]);
  if (c->caps & EC_CAP_UNMANAGED) fputs(" (unmanaged code)", stderr);
  fputc('\n', stderr);
}

EC_FN(void, ec_sandbox, (uint64_t caps)) {
  const char *e = getenv("EIDER_SANDBOX");
  if (e && strcmp(e, "off") == 0) {
    sb_state = EC_SB_OFF;
    return;
  }
  bool strict = e && strcmp(e, "strict") == 0;
  bool report = e && strcmp(e, "report") == 0;
  sb_cfg c;
  memset(&c, 0, sizeof c);
  c.caps = (uint32_t)caps;
  c.children = sb_allowed(&c, G_PROC);
  c.coarse = c.children || (c.caps & (EC_CAP_UNMANAGED | EC_CAP_FFI)) != 0;
  c.pid = (uint32_t)getpid();
  if (c.children && sb_has(&c, EC_CAP_SYSADMIN)) {
    /* io, fs, net and sysadmin: the program may do anything, itself or through a child */
    sb_state = EC_SB_NOTHING;
    if (report) sb_report(&c);
    return;
  }
  /* what the core reads from the file system on its own account: before it is closed */
  args_snapshot();
  /* an unprivileged process may filter only if no later exec can gain privileges through it */
  if (prctl(SB_PR_SET_NO_NEW_PRIVS, 1L, 0L, 0L, 0L) != 0 && strict) sb_fail("no_new_privs", errno);
  int abi = ll_abi();
  bool want_ll = !sb_has(&c, EC_CAP_FS) || !sb_has(&c, EC_CAP_NET);
  if (strict && want_ll && (abi < 1 || (!sb_has(&c, EC_CAP_NET) && abi < 4)))
    sb_fail(abi < 1 ? "Landlock" : "Landlock's TCP rules (ABI 4)", abi < 1 ? ENOSYS : EOPNOTSUPP);
  int ll = ll_apply(&c, abi);
  if (ll < 0 && strict) sb_fail("Landlock", errno);
  if (ll > 0) sb_state |= EC_SB_LANDLOCK | (ll << 8);

  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_sigaction = sb_on_sigsys;
  sa.sa_flags = SA_SIGINFO;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGSYS, &sa, NULL);
  static sb_prog prog; /* 16 KiB: not on the stack of whoever calls */
  sb_build(&prog, &c);
  struct sock_fprog fp;
  fp.len = (unsigned short)prog.n;
  fp.filter = prog.f;
  int err = prog.full ? E2BIG : 0;
  if (!err && syscall(SB_NR_SECCOMP, SB_SET_MODE_FILTER, SB_FLAG_TSYNC, &fp) != 0 &&
      prctl(SB_PR_SET_SECCOMP, 2L /* SECCOMP_MODE_FILTER */, &fp, 0L, 0L) != 0)
    err = errno;
  if (err) {
    if (strict) sb_fail("the seccomp filter", err);
  } else {
    sb_state |= EC_SB_SECCOMP | (c.coarse ? EC_SB_COARSE : 0) | (c.children ? EC_SB_CHILDREN : 0);
  }
  if (report) sb_report(&c);
}

#else /* not Linux on x86-64 or AArch64: no backend (docs/design/runtime-sandbox.md, "Other systems") */

EC_FN(void, ec_sandbox, (uint64_t caps)) {
  (void)caps;
  const char *e = getenv("EIDER_SANDBOX");
  if (e && strcmp(e, "off") == 0) {
    sb_state = EC_SB_OFF;
    return;
  }
  if (e && strcmp(e, "strict") == 0) {
    fputs("eider: sandbox: no backend for this system; EIDER_SANDBOX=strict asks for one\n", stderr);
    exit(101);
  }
  if (e && strcmp(e, "report") == 0) fputs("eider: sandbox: no backend for this system\n", stderr);
}

#endif
