// eider_core: the only hand-written C under Eider. Contract: core/ABI.md.
//
// Rules: no logic lives here. Each function is one OS operation with errors returned as
// -errno. Pointers never cross into Eider: data moves through two byte buffers. Eider fills
// `in` a byte at a time (arguments NUL-separated), calls an op, then reads `out` a byte at a
// time. Parsing, paths, recursion and formatting are Eider (std/).
//
// Portability: C11 + POSIX.1-2008, no compiler extensions except where marked. Exercised on
// Linux (glibc, x86-64); written for macOS and the BSDs (argument access differs per OS, see
// ec_args). Windows needs its own backend implementing ABI.md and is refused at compile time
// rather than half-supported.
#if defined(_WIN32)
#error "eider_core: no Windows backend yet (write eider_core_win32.c against core/ABI.md)"
#endif

/* Feature macros: each system's own "everything" switch. On the BSDs the default environment
   already exposes POSIX plus the BSD calls the core needs (flock, kqueue, accept4,
   arc4random_buf); defining _POSIX_C_SOURCE there would hide them. */
#if defined(__linux__)
#define _GNU_SOURCE 1 /* pipe2, accept4, epoll, eventfd, getrandom, MSG_NOSIGNAL */
#define _FILE_OFFSET_BITS 64 /* 64-bit off_t on 32-bit Linux too */
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#elif defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__) || defined(__DragonFly__)
#define EC_BSD 1
#if defined(__NetBSD__)
#define _NETBSD_SOURCE 1
#endif
#else
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700 /* realpath (XSI) */
#endif

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sched.h>
#include <signal.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <crt_externs.h>
#endif
#include "eider_core_ext.h"
#if defined(__linux__) || defined(__APPLE__) || defined(EC_BSD)
#include <sys/file.h> /* flock: not POSIX, but on every system with a backend here */
#define EC_HAVE_FLOCK 1
#endif
#if defined(__linux__)
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/random.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#define EC_EPOLL 1
#elif defined(__APPLE__) || defined(EC_BSD)
#include <sys/event.h>
#define EC_KQUEUE 1
#endif

/* Eider declares externs as `T f(...) __asm__("f")`, i.e. by raw symbol name. Where the
   platform decorates C names (Mach-O prefixes `_`), pin the raw name (GNU C extension). */
#if defined(__APPLE__)
#define EC_SYM(n) __asm__(#n)
#else
#define EC_SYM(n)
#endif
#define EC_FN(ret, name, params) ret name params EC_SYM(name); ret name params

/* Per-thread, so Eider threads (spawn) can do I/O independently. */
static _Thread_local unsigned char *in_p, *out_p;
static _Thread_local size_t in_len, in_cap, out_len, out_cap;

/* A thread's buffers are freed when it exits: the first allocation registers the thread with
   a pthread key whose destructor runs at thread exit (thread-local storage is still valid
   then). The main thread's buffers live until the process ends. */
static pthread_key_t buf_key;
static pthread_once_t buf_once = PTHREAD_ONCE_INIT;
static _Thread_local int buf_registered;

/* How far each buffer has been written since it was last wiped: the buffers can hold keys
   and plaintext (core/crypto), and wiping only the written part keeps that cheap. */
static _Thread_local size_t in_hw, out_hw;

/* Zero n bytes. memset through a volatile pointer, so the compiler can't drop it as a dead
   store before free (C11 has no memset_s everywhere). */
static void *(*const volatile memset_v)(void *, int, size_t) = memset;
static void wipe(unsigned char *p, size_t n) {
  if (p && n) memset_v(p, 0, n);
}

static size_t written(size_t len, size_t hw, size_t cap) {
  size_t n = (len > hw ? len : hw) + 1;
  return n < cap ? n : cap;
}

static void free_bufs(void *unused) {
  (void)unused;
  wipe(in_p, in_cap);
  wipe(out_p, out_cap);
  free(in_p);
  free(out_p);
  in_p = out_p = NULL;
  in_len = in_cap = out_len = out_cap = 0;
}

static void make_buf_key(void) {
  if (pthread_key_create(&buf_key, free_bufs) != 0) { fputs("eider_core: cannot create a thread key\n", stderr); exit(101); }
}

static void register_bufs(void) {
  if (buf_registered) return;
  pthread_once(&buf_once, make_buf_key);
  /* any non-NULL value makes the destructor run */
  if (pthread_setspecific(buf_key, &buf_registered) != 0) { fputs("eider_core: cannot register thread buffers\n", stderr); exit(101); }
  buf_registered = 1;
}

static void reserve(unsigned char **p, size_t *cap, size_t need) {
  if (need <= *cap) return;
  register_bufs();
  size_t n = *cap ? *cap : 256;
  while (n < need) {
    if (n > SIZE_MAX / 2) { fputs("eider_core: buffer too large\n", stderr); exit(101); }
    n *= 2;
  }
  /* not realloc: the old block is wiped before it is freed, so growing a buffer never
     leaves a copy of its contents in freed memory */
  unsigned char *q = malloc(n);
  if (!q) { fputs("eider_core: out of memory\n", stderr); exit(101); }
  if (*p) {
    memcpy(q, *p, *cap);
    wipe(*p, *cap);
    free(*p);
  }
  *p = q;
  *cap = n;
}

/* Internal invariants (docs/design/c-core-audit.md "Invariants"): checked in builds with -DEI_RT_CHECK_INVARIANTS. */
#ifdef EI_RT_CHECK_INVARIANTS
#define EI_INV(c) \
  do { \
    if (!(c)) { \
      fflush(stdout); \
      fprintf(stderr, "eider: internal invariant violated: %s (%s:%d)\n", #c, __FILE__, __LINE__); \
      abort(); \
    } \
  } while (0)
#else
#define EI_INV(c) ((void)0)
#endif

static void out_put(const void *d, size_t n) {
  reserve(&out_p, &out_cap, out_len + n + 1);
  if (n) memcpy(out_p + out_len, d, n);
  out_len += n;
  out_p[out_len] = 0;
  EI_INV(out_len <= out_cap); /* I4 */
  if (out_len > out_hw) out_hw = out_len;
}

/* in[k]: the k-th NUL-separated argument, or NULL past the last one. */
static const char *arg(int k) {
  reserve(&in_p, &in_cap, 1);
  in_p[in_len] = 0;
  size_t i = 0;
  for (; k > 0; k--) {
    while (i < in_len && in_p[i]) i++;
    if (i >= in_len) return NULL;
    i++;
  }
  EI_INV(i <= in_len); /* I4: the pointer is inside the input buffer, or on its terminator */
  return (const char *)in_p + i;
}

static int64_t fail(void) { return errno ? -(int64_t)errno : -EIO; }

/* Little-endian fields into out (the layouts in ABI.md). */
static void out_u32(uint32_t v) {
  unsigned char b[4];
  for (int i = 0; i < 4; i++) b[i] = (unsigned char)(v >> (8 * i));
  out_put(b, 4);
}

static void out_u64(uint64_t v) {
  unsigned char b[8];
  for (int i = 0; i < 8; i++) b[i] = (unsigned char)(v >> (8 * i));
  out_put(b, 8);
}

/* The whole of `in` as bytes (never NULL). */
static const unsigned char *in_bytes(void) {
  reserve(&in_p, &in_cap, 1);
  return in_p;
}

/* ---- signal numbers

   Eider uses one numbering on every system: the traditional numbers, which are also
   Linux's (HUP 1, INT 2, QUIT 3, ABRT 6, KILL 9, USR1 10, USR2 12, PIPE 13, ALRM 14, TERM 15,
   CHLD 17, CONT 18, STOP 19, TSTP 20, WINCH 28). Other systems translate here. */
static const int sig_map[][2] = {
  {1, SIGHUP}, {2, SIGINT}, {3, SIGQUIT}, {6, SIGABRT}, {9, SIGKILL}, {10, SIGUSR1},
  {12, SIGUSR2}, {13, SIGPIPE}, {14, SIGALRM}, {15, SIGTERM}, {17, SIGCHLD}, {18, SIGCONT},
  {19, SIGSTOP}, {20, SIGTSTP},
#if defined(SIGWINCH)
  {28, SIGWINCH},
#endif
};
#define SIG_COUNT (sizeof sig_map / sizeof sig_map[0])

/* Native number for Eider number `s` (0 stays 0, for kill's existence check); -1 if unknown. */
static int sig_native(int32_t s) {
  if (s == 0) return 0;
  for (size_t i = 0; i < SIG_COUNT; i++)
    if (sig_map[i][0] == s) return sig_map[i][1];
  return -1;
}

/* Eider number for native signal `n`; 0 if it has none. Async-signal-safe. */
static int sig_portable(int n) {
  for (size_t i = 0; i < SIG_COUNT; i++)
    if (sig_map[i][1] == n) return sig_map[i][0];
  return 0;
}

/* The signal pipe (ec_signal_fd): created once, never closed. The handler writes one byte,
   the signal's Eider number, per delivery. */
static int sig_pipe[2] = {-1, -1};
static pthread_mutex_t sig_pipe_mu = PTHREAD_MUTEX_INITIALIZER;

static void on_signal(int n) {
  int e = errno;
  unsigned char b = (unsigned char)sig_portable(n);
  (void)!write(sig_pipe[1], &b, 1); /* full pipe: the delivery is dropped, never blocks */
  errno = e;
}

/* SIGPIPE is ignored from the first socket, pipe or piped spawn on (ABI.md "SIGPIPE"). */
static pthread_once_t sigpipe_once = PTHREAD_ONCE_INIT;
static void ignore_sigpipe(void) {
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = SIG_IGN;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGPIPE, &sa, NULL);
}
static void ignore_sigpipe_once(void) { pthread_once(&sigpipe_once, ignore_sigpipe); }

/* Around fork: every signal blocked in the forking thread, so no handler of ours runs in the
   child before it has reset them. */
static void block_signals(sigset_t *old) {
  sigset_t all;
  sigfillset(&all);
  pthread_sigmask(SIG_SETMASK, &all, old);
}

static void restore_signals(const sigset_t *old) { pthread_sigmask(SIG_SETMASK, old, NULL); }

/* In a forked child, before exec (async-signal-safe calls only): signals the core delivers
   to the signal pipe, and SIGPIPE, go back to their defaults, and the mask is emptied, so the
   new program starts as it would from a shell. */
static void child_reset_signals(void) {
  struct sigaction dfl, cur;
  memset(&dfl, 0, sizeof dfl);
  dfl.sa_handler = SIG_DFL;
  sigemptyset(&dfl.sa_mask);
  for (size_t i = 0; i < SIG_COUNT; i++) {
    int n = sig_map[i][1];
    if (n == SIGKILL || n == SIGSTOP) continue;
    if (sigaction(n, NULL, &cur) == 0 && (cur.sa_handler == on_signal || n == SIGPIPE))
      sigaction(n, &dfl, NULL);
  }
  sigset_t none;
  sigemptyset(&none);
  sigprocmask(SIG_SETMASK, &none, NULL);
}

// ---- buffers

EC_FN(void, ec_in_clear, (void)) {
  in_len = 0;
  reserve(&in_p, &in_cap, 1);
  in_p[0] = 0;
}

EC_FN(void, ec_in_push, (int32_t b)) {
  reserve(&in_p, &in_cap, in_len + 2);
  in_p[in_len++] = (unsigned char)b;
  if (in_len > in_hw) in_hw = in_len;
  in_p[in_len] = 0;
}

/* The input buffer as a C string (always NUL-terminated). */
EC_FN(const char *, ec_in_cstr, (void)) {
  reserve(&in_p, &in_cap, 1);
  in_p[in_len] = 0;
  return (const char *)in_p;
}

EC_FN(int64_t, ec_out_len, (void)) { return (int64_t)out_len; }

EC_FN(int32_t, ec_out_byte, (int64_t i)) {
  return i >= 0 && (uint64_t)i < out_len ? out_p[i] : -1;
}

/* Bulk transfer (ABI.md "Buffers"): a List[u8] crosses in one call. The compiler passes an
   `extern "c"` parameter of type List[u8] as a pointer to its bytes and its length; Eider
   never sees the pointer. */
EC_FN(void, ec_in_append, (const uint8_t *p, uint64_t n)) {
  if (n > (uint64_t)SIZE_MAX - in_len - 2) { fputs("eider_core: buffer too large\n", stderr); exit(101); }
  reserve(&in_p, &in_cap, in_len + (size_t)n + 2);
  if (n) memcpy(in_p + in_len, p, (size_t)n);
  in_len += (size_t)n;
  if (in_len > in_hw) in_hw = in_len;
  in_p[in_len] = 0;
}

EC_FN(void, ec_in_set, (const uint8_t *p, uint64_t n)) {
  in_len = 0;
  ec_in_append(p, n);
}

/* Copies out[from, from + n) (clipped to out) to dst; returns the number of bytes copied. */
EC_FN(int64_t, ec_out_copy, (uint8_t *dst, uint64_t n, int64_t from)) {
  if (from < 0 || (uint64_t)from >= out_len) return 0;
  uint64_t avail = out_len - (uint64_t)from;
  if (n > avail) n = avail;
  if (n) memcpy(dst, out_p + from, (size_t)n);
  return (int64_t)n;
}

// ---- core extensions (core/eider_core_ext.h): for C linked into the same program that
// implements more of the ABI over these buffers (core/crypto). Never bound by Eider.

const unsigned char *ec_ext_in(size_t *len) {
  reserve(&in_p, &in_cap, 1);
  in_p[in_len] = 0;
  *len = in_len;
  return in_p;
}

unsigned char *ec_ext_out(size_t n) {
  wipe(out_p, written(out_len, out_hw, out_cap));
  out_len = out_hw = 0;
  if (n > SIZE_MAX - 1) { fputs("eider_core: buffer too large\n", stderr); exit(101); }
  reserve(&out_p, &out_cap, n + 1);
  out_len = out_hw = n;
  out_p[n] = 0;
  return out_p;
}

void ec_ext_out_truncate(size_t n) {
  if (n >= out_len) return;
  wipe(out_p + n, out_len - n);
  out_len = n;
}

void ec_ext_in_wipe(void) {
  wipe(in_p, written(in_len, in_hw, in_cap));
  in_len = in_hw = 0;
}

void ec_ext_wipe(void) {
  wipe(in_p, written(in_len, in_hw, in_cap));
  wipe(out_p, written(out_len, out_hw, out_cap));
  in_len = in_hw = out_len = out_hw = 0;
}

/* Length and bytes of a string literal (Eider bounds-checks i against ec_str_len). */
EC_FN(int64_t, ec_str_len, (const char *s)) { return (int64_t)strlen(s); }
EC_FN(int32_t, ec_str_byte, (const char *s, int64_t i)) { return (unsigned char)s[i]; }

static const char *resolver_text(int64_t e);

/* The text for status -errno `e`, or a resolver status (ec_dns_lookup), into out. */
EC_FN(void, ec_errstr, (int64_t e)) {
  out_len = 0;
  const char *m = e < 0 && e > -100000 ? strerror((int)-e) : resolver_text(e);
  out_put(m, strlen(m));
}

/* A portable kind for status e (errno values differ between systems; ABI.md "Error kinds"). */
EC_FN(int32_t, ec_err_kind, (int64_t e)) {
  if (e >= 0) return 0;
  if (e <= -1000001) return e == -1000001 ? 4 : e == -1000002 ? 17 : 18; /* resolver */
  if (e < -100000) return 0;
  int n = (int)-e;
  if (n == EAGAIN || n == EWOULDBLOCK) return 1;
  if (n == EINPROGRESS || n == EALREADY) return 2;
  if (n == EINTR) return 3;
  if (n == ENOENT) return 4;
  if (n == EEXIST) return 5;
  if (n == EPIPE) return 6;
  if (n == ECONNRESET || n == ECONNABORTED) return 7;
  if (n == ECONNREFUSED) return 8;
  if (n == ETIMEDOUT) return 9;
  if (n == EACCES || n == EPERM) return 10;
  if (n == EADDRINUSE) return 11;
  if (n == EADDRNOTAVAIL) return 12;
  if (n == ENOTCONN) return 13;
  if (n == EINVAL) return 14;
  if (n == ECHILD) return 15;
  if (n == ENOSYS || n == EAFNOSUPPORT || n == EPROTONOSUPPORT || n == ENOPROTOOPT || n == EOPNOTSUPP) return 16;
  return 0;
}

EC_FN(void, ec_exit, (int32_t code)) {
  fflush(stdout);
  exit(code);
}

// ---- process: arguments and environment

#if !defined(__APPLE__) && !defined(__linux__)
/* The BSDs pass (argc, argv, envp) to init_array functions (GNU C extension). */
static int saved_argc;
static char **saved_argv;
__attribute__((constructor)) static void save_args(int argc, char **argv) {
  saved_argc = argc;
  saved_argv = argv;
}
#endif

#if defined(__linux__)
/* The arguments as /proc/self/cmdline had them when the sandbox was applied (eider_sandbox.inc):
   a sandboxed program without `fs` cannot open the file later. NULL in every other program. */
static char *args_saved;
static size_t args_saved_len;
static void args_snapshot(void) {
  if (args_saved) return;
  FILE *f = fopen("/proc/self/cmdline", "rb");
  if (!f) return;
  size_t cap = 4096, len = 0, n;
  char *b = malloc(cap);
  while (b && (n = fread(b + len, 1, cap - len, f)) > 0) {
    len += n;
    if (len == cap) {
      char *nb = realloc(b, cap * 2);
      if (!nb) {
        free(b);
        b = NULL;
      }
      b = nb;
      cap *= 2;
    }
  }
  fclose(f);
  args_saved = b;
  args_saved_len = len;
}
#endif

/* argv into out, each argument followed by NUL. */
EC_FN(int64_t, ec_args, (void)) {
  out_len = 0;
#if defined(__linux__)
  if (args_saved) {
    out_put(args_saved, args_saved_len);
    return 0;
  }
#endif
#if defined(__APPLE__)
  int n = *_NSGetArgc();
  char **v = *_NSGetArgv();
  for (int i = 0; i < n; i++) out_put(v[i], strlen(v[i]) + 1);
  return 0;
#elif defined(__linux__)
  FILE *f = fopen("/proc/self/cmdline", "rb");
  if (!f) return fail();
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) out_put(buf, n);
  fclose(f);
  return 0;
#else
  if (!saved_argv) return -ENOSYS;
  for (int i = 0; i < saved_argc; i++) out_put(saved_argv[i], strlen(saved_argv[i]) + 1);
  return 0;
#endif
}

/* getenv(in[0]) into out; 1 if set, 0 if not. */
EC_FN(int32_t, ec_getenv, (void)) {
  out_len = 0;
  const char *v = getenv(arg(0));
  if (!v) return 0;
  out_put(v, strlen(v));
  return 1;
}

/* The current directory into out. */
EC_FN(int64_t, ec_cwd, (void)) {
  size_t cap = 256;
  for (;;) {
    char *buf = malloc(cap);
    if (!buf) return -ENOMEM;
    if (getcwd(buf, cap)) {
      out_len = 0;
      out_put(buf, strlen(buf));
      free(buf);
      return 0;
    }
    int e = errno;
    free(buf);
    if (e != ERANGE) return -(int64_t)e;
    cap *= 2;
  }
}

/* The canonical absolute path of in[0] (every symlink, `.` and `..` resolved) into out. */
EC_FN(int64_t, ec_realpath, (void)) {
  char *r = realpath(arg(0), NULL);
  if (!r) return fail();
  out_len = 0;
  out_put(r, strlen(r));
  free(r);
  return 0;
}

/* Write in[] to fd 1 or 2, after flushing Eider's buffered `print` output. */
EC_FN(int64_t, ec_write_fd, (int32_t fd)) {
  fflush(stdout);
  size_t i = 0;
  while (i < in_len) {
    ssize_t w = write(fd, in_p + i, in_len - i);
    if (w < 0) {
      if (errno == EINTR) continue;
      return fail();
    }
    i += (size_t)w;
  }
  return 0;
}

// ---- file operations of a task (ABI.md "Async file I/O"; the ring itself is further down)

/* A task's file operations go through io_uring where the system has it: the task parks until
   the kernel has finished, and its worker runs other tasks meanwhile. ur_on says whether the
   caller is such a task; ur_run is one operation: the system call's result (>= 0, or -errno),
   or UR_NONE when the ring did not take it (it is full, or the kernel sent the operation
   back), and the caller then makes the system call itself.

   A function that calls ur_run can come back on another thread (the task parked and another
   worker resumed it), and while it was parked the thread it left ran other tasks, which used
   that thread's `in` and `out`. So such a function
   - copies what it needs of `in` to the heap before the first ur_run (in_dup),
   - gives the kernel heap memory only, which is freed after the operation's completion has
     been read and never before, and
   - afterwards touches thread-local state (`in`, `out`, errno) only through EC_NOINLINE
     functions: the address of a thread-local that was computed before the park is the old
     thread's (#204). */
#define EC_NOINLINE __attribute__((noinline))
EC_NOINLINE static void out_reset(void);
#define UR_NONE INT64_MIN
enum { UR_FSYNC = 3, UR_READ = 22, UR_WRITE = 23 };
#if defined(__linux__)
static int ur_on(void);
static int64_t ur_run(int opcode, int fd, uint64_t off, const void *addr, uint32_t len, uint32_t op_flags);
#else
static int ur_on(void) { return 0; }
static int64_t ur_run(int opcode, int fd, uint64_t off, const void *addr, uint32_t len, uint32_t op_flags) {
  (void)opcode; (void)fd; (void)off; (void)addr; (void)len; (void)op_flags;
  return UR_NONE;
}
#endif

/* The whole of `in` as a heap copy with a NUL after it (NULL: no memory). */
EC_NOINLINE static unsigned char *in_dup(size_t *n) {
  unsigned char *b = malloc(in_len + 1);
  if (!b) return NULL;
  if (in_len) memcpy(b, in_p, in_len);
  b[in_len] = 0;
  *n = in_len;
  return b;
}

/* A heap copy of what `in` or `out` holds is wiped before it is freed, as the buffers are. */
static void heap_done(unsigned char *b, size_t n) {
  wipe(b, n);
  free(b);
}

/* The result of a read into this thread's out: the r bytes at b (r < 0: an error, out is
   empty). b is wiped and freed. */
EC_NOINLINE static int64_t out_take(unsigned char *b, int64_t r) {
  out_len = 0;
  reserve(&out_p, &out_cap, 1);
  out_p[0] = 0;
  if (r > 0) out_put(b, (size_t)r);
  heap_done(b, r > 0 ? (size_t)r : 0);
  return r;
}

/* The system calls behind the operations, for after a ur_run: -errno on failure, EINTR retried.
   off < 0 reads or writes at the descriptor's position. */
EC_NOINLINE static int64_t sys_read(int fd, void *b, size_t n, int64_t off) {
  ssize_t r;
  do r = off < 0 ? read(fd, b, n) : pread(fd, b, n, (off_t)off); while (r < 0 && errno == EINTR);
  return r < 0 ? fail() : (int64_t)r;
}

EC_NOINLINE static int64_t sys_write(int fd, const void *b, size_t n, int64_t off) {
  ssize_t w;
  do w = off < 0 ? write(fd, b, n) : pwrite(fd, b, n, (off_t)off); while (w < 0 && errno == EINTR);
  return w < 0 ? fail() : (int64_t)w;
}

/* open(2) of in[0] (before any ur_run: the path is still this thread's). Opening and stat
   stay system calls in a task: the kernel tries an open that comes through the ring with
   O_NONBLOCK first, which changes what opening a FIFO or a terminal does, and has no way to try
   a stat without waiting, so each would cost a hand-off to a kernel worker to save a call that
   takes a microsecond on any local file system. */
EC_NOINLINE static int64_t open_in_path(int flags, int mode) {
  int fd;
  do fd = open(arg(0), flags, (mode_t)mode); while (fd < 0 && errno == EINTR);
  return fd < 0 ? fail() : fd;
}

EC_NOINLINE static int64_t sys_close(int fd) { return close(fd) == 0 ? 0 : fail(); }

/* The operations of a task: through the ring, else the system call. Positional only: the
   kernel serializes read(2) and write(2) on a descriptor's position and io_uring does not, so
   the calls that use the position (ec_read_fd, ec_fd_write) stay system calls. */
#define UR_RW_MAX ((size_t)1 << 30)
static int64_t f_read(int fd, void *b, size_t n, int64_t off) {
  if (n > UR_RW_MAX) n = UR_RW_MAX;
  int64_t r = ur_run(UR_READ, fd, (uint64_t)off, b, (uint32_t)n, 0);
  return r != UR_NONE ? r : sys_read(fd, b, n, off);
}

/* A write of a task. Most writes only copy into the page cache and never wait, and a request
   through the ring for one costs several times the system call where the file system cannot
   do a buffered write without waiting (ext4: the kernel hands the request to one of its
   worker threads). So:
   - first the write that does not wait (pwritev2 with RWF_NOWAIT): done in one system call
     where the file system has it (XFS, btrfs; ext4 for O_DIRECT) and nothing is in the way;
   - it would wait (EAGAIN: the page is not in memory, writeback is throttled, O_DIRECT or
     O_SYNC has to reach the disk): through the ring, the task parks;
   - the file system cannot say (EOPNOTSUPP and the rest): through the ring if the descriptor
     writes through to the disk (O_DIRECT, O_SYNC, O_DSYNC), which is the write that is slow;
     else the system call, as a thread makes it. */
#ifdef EC_TEST_HOOKS
/* Test hook: non-zero sends every write of a task through the ring. */
atomic_int ec_test_ring_writes;
#endif
static atomic_int no_nowait_write; /* the kernel has no pwritev2 (before 4.6) */

EC_NOINLINE static int write_nowait(int fd, const void *b, size_t n, int64_t off, int64_t *res) {
#if defined(__linux__) && defined(SYS_pwritev2)
  if (!atomic_load_explicit(&no_nowait_write, memory_order_relaxed)) {
    struct iovec v = {(void *)(uintptr_t)b, n};
    unsigned long lo = (unsigned long)(uint64_t)off, hi = sizeof(long) > 4 ? 0UL : (unsigned long)((uint64_t)off >> 32);
    long r = syscall(SYS_pwritev2, fd, &v, 1, lo, hi, 8 /* RWF_NOWAIT */);
    if (r >= 0) {
      *res = r;
      return 1;
    }
    if (errno == EAGAIN) return 2; /* it would wait: the ring */
    if (errno == ENOSYS) atomic_store_explicit(&no_nowait_write, 1, memory_order_relaxed);
  }
  int fl = fcntl(fd, F_GETFL);
  int through = O_SYNC | O_DSYNC;
#ifdef O_DIRECT
  through |= O_DIRECT;
#endif
  return fl >= 0 && (fl & through) ? 2 : 0;
#else
  (void)fd; (void)b; (void)n; (void)off; (void)res;
  return 2;
#endif
}

static int64_t f_write(int fd, const void *b, size_t n, int64_t off) {
  if (n > UR_RW_MAX) n = UR_RW_MAX;
  int64_t r = 0;
  int how = 2;
#ifdef EC_TEST_HOOKS
  if (!atomic_load(&ec_test_ring_writes))
#endif
    how = write_nowait(fd, b, n, off, &r);
  if (how == 1) return r;
  if (how == 2) {
    r = ur_run(UR_WRITE, fd, (uint64_t)off, b, (uint32_t)n, 0);
    if (r != UR_NONE) return r;
  }
  return sys_write(fd, b, n, off);
}

#define EC_READ_MAX ((int64_t)1 << 20)

/* One read of up to n bytes from fd into out: read(2), or pread(2) at off when off >= 0. */
EC_NOINLINE static int64_t read_out(int32_t fd, size_t n, int64_t off) {
  out_len = 0;
  reserve(&out_p, &out_cap, n + 1);
  ssize_t r;
  do r = off < 0 ? read(fd, out_p, n) : pread(fd, out_p, n, (off_t)off); while (r < 0 && errno == EINTR);
  if (r < 0) {
    out_p[0] = 0;
    return fail();
  }
  out_len = (size_t)r;
  out_p[out_len] = 0;
  return (int64_t)r;
}

/* What the page cache has of [off, off + n) of fd, into out, without waiting for the disk
   (preadv2 with RWF_NOWAIT): the count (it can be short), 0 at the end of the file, or UR_NONE
   when the kernel would have to wait or cannot say. Nothing parks here, so a task whose data is
   in memory reads it with one system call, as a thread does. */
#ifdef EC_TEST_HOOKS
/* Test hook (tests/core/uring_test.c; built only with -DEC_TEST_HOOKS): non-zero makes every read
   of a task take the ring, as if nothing were in the page cache. */
atomic_int ec_test_cold_reads;
#endif

EC_NOINLINE static int64_t read_cached(int32_t fd, size_t n, int64_t off) {
#ifdef EC_TEST_HOOKS
  if (atomic_load(&ec_test_cold_reads)) return UR_NONE;
#endif
#if defined(__linux__) && defined(SYS_preadv2)
  out_len = 0;
  reserve(&out_p, &out_cap, n + 1);
  struct iovec v = {out_p, n};
  unsigned long lo = (unsigned long)(uint64_t)off, hi = sizeof(long) > 4 ? 0UL : (unsigned long)((uint64_t)off >> 32);
  long r = syscall(SYS_preadv2, fd, &v, 1, lo, hi, 8 /* RWF_NOWAIT */);
  if (r >= 0) {
    out_len = (size_t)r;
    out_p[out_len] = 0;
    if (out_len > out_hw) out_hw = out_len;
    return r;
  }
  out_p[0] = 0;
#else
  (void)fd; (void)n; (void)off;
#endif
  return UR_NONE;
}

/* ec_fd_pread in a task: from the page cache if it is there, else through the ring into a heap
   buffer that is copied to the out of the thread the task is on by then. */
EC_NOINLINE static int64_t pread_task(int32_t fd, size_t n, int64_t off) {
  int64_t r = read_cached(fd, n, off);
  if (r != UR_NONE) return r;
  unsigned char *b = malloc(n);
  if (!b) return read_out(fd, n, off);
  return out_take(b, f_read(fd, b, n, off));
}

/* Read up to max bytes (at most EC_READ_MAX per call) from fd into out, replacing it.
   Returns the count, 0 at end of file, -errno on error; EINTR is retried. */
EC_FN(int64_t, ec_read_fd, (int32_t fd, int64_t max)) {
  if (fd < 0 || max <= 0) {
    out_reset();
    return -EINVAL;
  }
  return read_out(fd, (size_t)(max < EC_READ_MAX ? max : EC_READ_MAX), -1);
}

/* A pipe with both ends close-on-exec (atomically where the OS has pipe2). */
static int cloexec_pipe(int p[2]) {
#if defined(__linux__)
  return pipe2(p, O_CLOEXEC);
#else
  if (pipe(p) != 0) return -1;
  if (fcntl(p[0], F_SETFD, FD_CLOEXEC) == 0 && fcntl(p[1], F_SETFD, FD_CLOEXEC) == 0) return 0;
  int e = errno;
  close(p[0]);
  close(p[1]);
  errno = e;
  return -1;
#endif
}

static void close_fd(int *fd) {
  if (*fd >= 0) close(*fd);
  *fd = -1;
}

static int64_t now_ms(void) {
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return (int64_t)t.tv_sec * 1000 + (int64_t)t.tv_nsec / 1000000;
}

/* In the child: a close-on-exec copy of `fd` above 0..2, so the dup2s onto 1 and 2 can't
   overwrite it (our pipes only land on 0..2 if the parent had closed its stdio). */
static int above_stdio(int fd) {
  return fd >= 0 && fd <= 2 ? fcntl(fd, F_DUPFD_CLOEXEC, 3) : fd;
}

#define EC_RUN_TIMEOUT 256
#define EC_RUN_GRACE_MS 200

// ---- files: the path is in[0]

/* ec_read_file in a task: open, read to the end through the ring, close. The same results as
   below: the error of the open, -EIO for a failed read. */
EC_NOINLINE static int64_t read_file_task(void) {
  int64_t fd = open_in_path(O_RDONLY | O_CLOEXEC, 0);
  if (fd < 0) return fd;
  struct stat st;
  size_t cap = 65536, len = 0;
  if (fstat((int)fd, &st) == 0 && st.st_size > 0 && (uint64_t)st.st_size < SIZE_MAX / 2) cap = (size_t)st.st_size + 1;
  unsigned char *b = malloc(cap);
  int64_t r = b ? 0 : -EIO;
  while (b) {
    if (len == cap) { /* the file is longer than it said: twice the room */
      unsigned char *nb = cap > SIZE_MAX / 2 ? NULL : malloc(cap * 2);
      if (!nb) {
        r = -EIO;
        break;
      }
      memcpy(nb, b, len);
      heap_done(b, len);
      b = nb;
      cap *= 2;
    }
    r = f_read((int)fd, b + len, cap - len, (int64_t)len);
    if (r <= 0) break;
    len += (size_t)r;
  }
  sys_close((int)fd);
  if (!b) {
    out_reset(); /* this thread's: the task may have moved */
    return -EIO;
  }
  return out_take(b, r < 0 ? -EIO : (int64_t)len);
}

EC_FN(int64_t, ec_read_file, (void)) {
  out_reset();
  if (ur_on()) return read_file_task();
  FILE *f = fopen(arg(0), "rb");
  if (!f) return fail();
  char buf[65536];
  size_t n;
  while ((n = fread(buf, 1, sizeof buf, f)) > 0) out_put(buf, n);
  int bad = ferror(f);
  fclose(f);
  return bad ? -EIO : (int64_t)out_len;
}

/* ec_write_file and ec_write_file_mode in a task: open, write everything through the ring,
   close. b is the heap copy of in (path NUL data, n bytes). An error after the open is -EIO
   for ec_write_file (`exact` 0), the write's own for ec_write_file_mode. */
EC_NOINLINE static int64_t write_file_task(unsigned char *b, size_t n, int32_t append, int mode, int exact) {
  size_t at = strlen((const char *)b) + 1;
  if (at > n) at = n; /* no data: only the path */
  int64_t fd = open_in_path(O_WRONLY | O_CREAT | O_CLOEXEC | (append ? O_APPEND : O_TRUNC), mode);
  if (fd < 0) {
    heap_done(b, n);
    return fd;
  }
  int64_t r = 0, off = 0;
  while (at < n) {
    r = f_write((int)fd, b + at, n - at, off); /* an append ignores the offset */
    if (r < 0) break;
    if (r == 0) {
      r = -EIO;
      break;
    }
    at += (size_t)r;
    off += r;
  }
  heap_done(b, n);
  int64_t c = sys_close((int)fd);
  if (r < 0) return exact ? r : -EIO;
  return c < 0 ? -EIO : 0;
}

/* in = path NUL data... ; append != 0 appends instead of replacing. */
EC_FN(int64_t, ec_write_file, (int32_t append)) {
  if (ur_on()) {
    size_t tn;
    unsigned char *tb = in_dup(&tn);
    if (tb) return write_file_task(tb, tn, append, 0666, 0);
  }
  const char *path = arg(0);
  size_t off = strlen(path) + 1, n = in_len > off ? in_len - off : 0;
  FILE *f = fopen(path, append ? "ab" : "wb");
  if (!f) return fail();
  size_t w = n ? fwrite(in_p + off, 1, n, f) : 0;
  if (fclose(f) != 0 || w != n) return -EIO;
  return 0;
}

/* ec_write_file, but a file that is created gets `mode & 07777` (before the umask) in the same
   open(2), so it is never more permissive than asked; an existing file keeps its mode. */
EC_FN(int64_t, ec_write_file_mode, (int32_t append, int32_t mode)) {
  const char *path = arg(0);
  size_t off = strlen(path) + 1, n = in_len > off ? in_len - off : 0;
  if (mode < 0 || mode > 07777) return -EINVAL;
  if (ur_on()) {
    size_t tn;
    unsigned char *tb = in_dup(&tn);
    if (tb) return write_file_task(tb, tn, append, mode, 1);
  }
  int fd;
  do fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | (append ? O_APPEND : O_TRUNC), (mode_t)mode);
  while (fd < 0 && errno == EINTR);
  if (fd < 0) return fail();
  const unsigned char *p = in_p + off;
  while (n > 0) {
    ssize_t w = write(fd, p, n);
    if (w < 0) {
      if (errno == EINTR) continue;
      int64_t e = fail();
      close(fd);
      return e;
    }
    p += w;
    n -= (size_t)w;
  }
  return close(fd) != 0 ? -EIO : 0;
}

/* in[0] path: its permission bits set to `mode` (0 to 07777; chmod(2), follows symlinks). */
EC_FN(int64_t, ec_chmod, (int32_t mode)) {
  if (mode < 0 || mode > 07777) return -EINVAL;
  return chmod(arg(0), (mode_t)mode) == 0 ? 0 : fail();
}

/* Entry names into out, each followed by NUL ("." and ".." skipped; order unspecified). */
EC_FN(int64_t, ec_list_dir, (void)) {
  out_len = 0;
  DIR *d = opendir(arg(0));
  if (!d) return fail();
  struct dirent *e;
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
    out_put(e->d_name, strlen(e->d_name) + 1);
  }
  closedir(d);
  return 0;
}

/* 0 missing, 1 file, 2 directory, 3 other, 4 symlink (only when follow == 0). */
EC_FN(int32_t, ec_kind, (int32_t follow)) {
  struct stat st;
  if ((follow ? stat(arg(0), &st) : lstat(arg(0), &st)) != 0) return 0;
  if (S_ISLNK(st.st_mode)) return 4;
  return S_ISREG(st.st_mode) ? 1 : S_ISDIR(st.st_mode) ? 2 : 3;
}

EC_FN(int64_t, ec_mkdir, (void)) { return mkdir(arg(0), 0777) == 0 ? 0 : fail(); }
/* Removes a file, a symlink (never its target) or an empty directory. */
EC_FN(int64_t, ec_remove, (void)) { return remove(arg(0)) == 0 ? 0 : fail(); }
/* in = from NUL to */
EC_FN(int64_t, ec_rename, (void)) { return rename(arg(0), arg(1)) == 0 ? 0 : fail(); }
/* in = target NUL linkpath */
EC_FN(int64_t, ec_symlink, (void)) { return symlink(arg(0), arg(1)) == 0 ? 0 : fail(); }

// ---- file descriptors (ABI.md "File descriptors")

/* Eider open flags (the same on every system) -> O_* flags. Always close-on-exec. */
#define EC_O_ACCESS 3
#define EC_O_CREATE 4
#define EC_O_EXCL 8
#define EC_O_TRUNC 16
#define EC_O_APPEND 32
#define EC_O_NONBLOCK 64
#define EC_O_DIRECTORY 128
#define EC_O_NOFOLLOW 256
#define EC_O_ALL 511

/* in[0] path. Returns the new descriptor. */
EC_FN(int64_t, ec_fd_open, (int32_t flags, int32_t mode)) {
  if (flags < 0 || (flags & ~EC_O_ALL) || (flags & EC_O_ACCESS) == 3) return -EINVAL;
  int acc = flags & EC_O_ACCESS;
  int f = (acc == 0 ? O_RDONLY : acc == 1 ? O_WRONLY : O_RDWR) | O_CLOEXEC;
  if (flags & EC_O_CREATE) f |= O_CREAT;
  if (flags & EC_O_EXCL) f |= O_EXCL;
  if (flags & EC_O_TRUNC) f |= O_TRUNC;
  if (flags & EC_O_APPEND) f |= O_APPEND;
  if (flags & EC_O_NONBLOCK) f |= O_NONBLOCK;
  if (flags & EC_O_DIRECTORY) f |= O_DIRECTORY;
  if (flags & EC_O_NOFOLLOW) f |= O_NOFOLLOW;
  int fd;
  do fd = open(arg(0), f, (mode_t)(mode & 07777)); while (fd < 0 && errno == EINTR);
  return fd < 0 ? fail() : fd;
}

/* close(2). EINTR counts as closed (on Linux and the BSDs the descriptor is gone). */
EC_FN(int64_t, ec_fd_close, (int32_t fd)) {
  if (close(fd) == 0 || errno == EINTR) return 0;
  return fail();
}

/* One write(2) of in: the count written (may be short). EINTR is retried. */
EC_FN(int64_t, ec_fd_write, (int32_t fd)) {
  const unsigned char *b = in_bytes();
  ssize_t w;
  do w = write(fd, b, in_len); while (w < 0 && errno == EINTR);
  return w < 0 ? fail() : (int64_t)w;
}

/* One pread(2) of up to max bytes (at most EC_READ_MAX) at offset off into out. */
EC_FN(int64_t, ec_fd_pread, (int32_t fd, int64_t max, int64_t off)) {
  if (fd < 0 || max <= 0 || off < 0) {
    out_reset();
    return -EINVAL;
  }
  size_t n = (size_t)(max < EC_READ_MAX ? max : EC_READ_MAX);
  if (ur_on()) return pread_task(fd, n, off);
  return read_out(fd, n, off);
}

/* One pwrite(2) of in at offset off: the count written. */
EC_NOINLINE static int64_t pwrite_task(int32_t fd, unsigned char *b, size_t n, int64_t off) {
  int64_t r = f_write(fd, b, n, off);
  heap_done(b, n);
  return r;
}

EC_FN(int64_t, ec_fd_pwrite, (int32_t fd, int64_t off)) {
  if (off < 0) return -EINVAL;
  if (ur_on()) {
    size_t tn;
    unsigned char *tb = in_dup(&tn);
    if (tb) return pwrite_task(fd, tb, tn, off);
  }
  const unsigned char *b = in_bytes();
  ssize_t w;
  do w = pwrite(fd, b, in_len, (off_t)off); while (w < 0 && errno == EINTR);
  return w < 0 ? fail() : (int64_t)w;
}

/* lseek(2); whence 0 start, 1 current, 2 end. The new offset. */
EC_FN(int64_t, ec_fd_seek, (int32_t fd, int64_t off, int32_t whence)) {
  int w = whence == 0 ? SEEK_SET : whence == 1 ? SEEK_CUR : whence == 2 ? SEEK_END : -1;
  if (w < 0) return -EINVAL;
  off_t r = lseek(fd, (off_t)off, w);
  return r < 0 ? fail() : (int64_t)r;
}

/* Flush to stable storage: data_only != 0 is fdatasync (metadata only as needed to read the
   data back). On macOS both are fcntl(F_FULLFSYNC): its fsync does not reach the disk. */
EC_NOINLINE static int64_t sync_here(int32_t fd, int32_t data_only);

EC_FN(int64_t, ec_fd_sync, (int32_t fd, int32_t data_only)) {
  if (ur_on()) { /* the slowest of them: the task parks until the disk has the data */
    int64_t r = ur_run(UR_FSYNC, fd, 0, NULL, 0, data_only ? 1 : 0 /* IORING_FSYNC_DATASYNC */);
    if (r != UR_NONE) return r < 0 ? r : 0;
  }
  return sync_here(fd, data_only);
}

EC_NOINLINE static int64_t sync_here(int32_t fd, int32_t data_only) {
  int r;
#if defined(__APPLE__)
  (void)data_only;
  do r = fcntl(fd, F_FULLFSYNC); while (r < 0 && errno == EINTR);
#else
  do r = data_only ? fdatasync(fd) : fsync(fd); while (r < 0 && errno == EINTR);
#endif
  return r < 0 ? fail() : 0;
}

EC_FN(int64_t, ec_fd_truncate, (int32_t fd, int64_t len)) {
  if (len < 0) return -EINVAL;
  int r;
  do r = ftruncate(fd, (off_t)len); while (r < 0 && errno == EINTR);
  return r < 0 ? fail() : 0;
}

/* stat layout into out: size, kind, mode, mtime (ns since the epoch), 8 bytes LE each. */
static void stat_put(const struct stat *st) {
  int64_t kind = S_ISREG(st->st_mode) ? 1 : S_ISDIR(st->st_mode) ? 2 : S_ISLNK(st->st_mode) ? 4
               : S_ISFIFO(st->st_mode) ? 5 : S_ISSOCK(st->st_mode) ? 6 : S_ISCHR(st->st_mode) ? 7
               : S_ISBLK(st->st_mode) ? 8 : 3;
#if defined(__APPLE__)
  const struct timespec *m = &st->st_mtimespec;
#else
  const struct timespec *m = &st->st_mtim;
#endif
  out_len = 0;
  out_u64((uint64_t)(int64_t)st->st_size);
  out_u64((uint64_t)kind);
  out_u64((uint64_t)(st->st_mode & 07777));
  out_u64((uint64_t)((int64_t)m->tv_sec * 1000000000 + (int64_t)m->tv_nsec));
  out_u64((uint64_t)((int64_t)st->st_blocks * 512)); /* allocated on disk: less than the size for a sparse file */
}

EC_FN(int64_t, ec_fd_stat, (int32_t fd)) {
  struct stat st;
  out_len = 0;
  if (fstat(fd, &st) != 0) return fail();
  stat_put(&st);
  return 0;
}

/* in[0] path; follow == 0 describes a final symlink itself (kind 4). */
EC_FN(int64_t, ec_stat, (int32_t follow)) {
  struct stat st;
  out_len = 0;
  if ((follow ? stat(arg(0), &st) : lstat(arg(0), &st)) != 0) return fail();
  stat_put(&st);
  return 0;
}

/* in[0] path: statvfs(3) into out, seven u64: fragment size, blocks, free blocks, blocks available to
   a process without privilege, inodes, free inodes, inodes available (blocks count fragment-size units). */
EC_FN(int64_t, ec_statvfs, (void)) {
  struct statvfs v;
  out_len = 0;
  if (statvfs(arg(0), &v) != 0) return fail();
  out_u64((uint64_t)v.f_frsize);
  out_u64((uint64_t)v.f_blocks);
  out_u64((uint64_t)v.f_bfree);
  out_u64((uint64_t)v.f_bavail);
  out_u64((uint64_t)v.f_files);
  out_u64((uint64_t)v.f_ffree);
  out_u64((uint64_t)v.f_favail);
  return 0;
}

/* in[0] path: its access and modification times set to now (utimensat; follows symlinks). */
EC_FN(int64_t, ec_touch, (void)) { return utimensat(AT_FDCWD, arg(0), NULL, 0) == 0 ? 0 : fail(); }

EC_FN(int64_t, ec_fd_chmod, (int32_t fd, int32_t mode)) {
  return fchmod(fd, (mode_t)(mode & 07777)) == 0 ? 0 : fail();
}

/* flock(2): op 0 unlock, 1 shared, 2 exclusive; +4 don't wait (-EWOULDBLOCK if held). */
EC_FN(int64_t, ec_fd_lock, (int32_t fd, int32_t op)) {
#if defined(EC_HAVE_FLOCK)
  int kind = op & 3, o = kind == 0 ? LOCK_UN : kind == 1 ? LOCK_SH : kind == 2 ? LOCK_EX : -1;
  if (o < 0 || op < 0 || op > 7) return -EINVAL;
  if (op & 4) o |= LOCK_NB;
  int r;
  do r = flock(fd, o); while (r < 0 && errno == EINTR);
  return r < 0 ? fail() : 0;
#else
  (void)fd;
  (void)op;
  return -ENOSYS;
#endif
}

/* O_NONBLOCK on (on != 0) or off. */
EC_FN(int64_t, ec_fd_nonblock, (int32_t fd, int32_t on)) {
  int fl = fcntl(fd, F_GETFL);
  if (fl < 0) return fail();
  fl = on ? fl | O_NONBLOCK : fl & ~O_NONBLOCK;
  return fcntl(fd, F_SETFL, fl) == 0 ? 0 : fail();
}

/* A close-on-exec duplicate (the lowest free descriptor). */
EC_FN(int64_t, ec_fd_dup, (int32_t fd)) {
  int r = fcntl(fd, F_DUPFD_CLOEXEC, 0);
  return r < 0 ? fail() : r;
}

/* Two descriptors into out (4 bytes LE each). */
static void two_fds(int a, int b) {
  out_len = 0;
  out_u32((uint32_t)a);
  out_u32((uint32_t)b);
}

/* A close-on-exec pipe: out = read end, write end. */
EC_FN(int64_t, ec_pipe, (void)) {
  int p[2];
  out_len = 0;
  ignore_sigpipe_once();
  if (cloexec_pipe(p) != 0) return fail();
  two_fds(p[0], p[1]);
  return 0;
}

// ---- sockets (ABI.md "Sockets" and "Addresses")

#if defined(__APPLE__) || defined(EC_BSD)
#define EC_SA_LEN 1 /* sockaddrs carry their length */
#endif

/* AF_VSOCK (Linux): sockets between a virtual machine and its host, addressed by a context id
   and a port. The structure is the kernel's (linux/vm_sockets.h), spelled out here so that the
   core builds against a libc whose headers lack it. */
#if defined(__linux__)
#if !defined(AF_VSOCK)
#define AF_VSOCK 40
#endif
struct ec_sockaddr_vm {
  sa_family_t svm_family;
  unsigned short svm_reserved1;
  unsigned int svm_port;
  unsigned int svm_cid;
  unsigned char svm_zero[sizeof(struct sockaddr) - sizeof(sa_family_t) - sizeof(unsigned short) - 2 * sizeof(unsigned int)];
};
#define EC_VSOCK 1
#endif

/* An Eider address (bytes [0, n) of `a`) as a sockaddr; its length, or 0 if malformed. */
static socklen_t addr_get(const unsigned char *a, size_t n, struct sockaddr_storage *ss) {
  memset(ss, 0, sizeof *ss);
  if (n < 3) return 0;
  uint16_t port = (uint16_t)((a[1] << 8) | a[2]);
  if (a[0] == 4 && n == 7) {
    struct sockaddr_in *s = (struct sockaddr_in *)ss;
    s->sin_family = AF_INET;
    s->sin_port = htons(port);
    memcpy(&s->sin_addr, a + 3, 4);
#if defined(EC_SA_LEN)
    s->sin_len = sizeof *s;
#endif
    return sizeof *s;
  }
  if (a[0] == 6 && n == 23) {
    struct sockaddr_in6 *s = (struct sockaddr_in6 *)ss;
    s->sin6_family = AF_INET6;
    s->sin6_port = htons(port);
    memcpy(&s->sin6_addr, a + 3, 16);
    s->sin6_scope_id = (uint32_t)a[19] | (uint32_t)a[20] << 8 | (uint32_t)a[21] << 16 | (uint32_t)a[22] << 24;
#if defined(EC_SA_LEN)
    s->sin6_len = sizeof *s;
#endif
    return sizeof *s;
  }
  if (a[0] == 1) {
    struct sockaddr_un *s = (struct sockaddr_un *)ss;
    size_t plen = n - 3;
    if (plen >= sizeof s->sun_path) return 0;
    s->sun_family = AF_UNIX;
    memcpy(s->sun_path, a + 3, plen);
    /* a pathname gets its NUL; an abstract name (Linux, leading NUL) is exactly its bytes;
       an empty path is the unnamed address */
    size_t len = offsetof(struct sockaddr_un, sun_path) + plen + (plen > 0 && a[3] != 0 ? 1 : 0);
#if defined(EC_SA_LEN)
    s->sun_len = (unsigned char)len;
#endif
    return (socklen_t)len;
  }
#if defined(EC_VSOCK)
  if (a[0] == 40 && n == 11) {
    struct ec_sockaddr_vm *s = (struct ec_sockaddr_vm *)ss;
    s->svm_family = AF_VSOCK;
    s->svm_cid = (uint32_t)a[3] | (uint32_t)a[4] << 8 | (uint32_t)a[5] << 16 | (uint32_t)a[6] << 24;
    s->svm_port = (uint32_t)a[7] | (uint32_t)a[8] << 8 | (uint32_t)a[9] << 16 | (uint32_t)a[10] << 24;
    return sizeof *s;
  }
#endif
  return 0;
}

/* A sockaddr as an Eider address, appended to out. */
static void addr_put(const struct sockaddr_storage *ss, socklen_t len) {
  unsigned char h[3] = {0, 0, 0};
  if (ss->ss_family == AF_INET && len >= (socklen_t)sizeof(struct sockaddr_in)) {
    const struct sockaddr_in *s = (const struct sockaddr_in *)ss;
    uint16_t port = ntohs(s->sin_port);
    h[0] = 4; h[1] = (unsigned char)(port >> 8); h[2] = (unsigned char)port;
    out_put(h, 3);
    out_put(&s->sin_addr, 4);
  } else if (ss->ss_family == AF_INET6 && len >= (socklen_t)sizeof(struct sockaddr_in6)) {
    const struct sockaddr_in6 *s = (const struct sockaddr_in6 *)ss;
    uint16_t port = ntohs(s->sin6_port);
    h[0] = 6; h[1] = (unsigned char)(port >> 8); h[2] = (unsigned char)port;
    out_put(h, 3);
    out_put(&s->sin6_addr, 16);
    out_u32(s->sin6_scope_id);
  } else if (ss->ss_family == AF_UNIX) {
    const struct sockaddr_un *s = (const struct sockaddr_un *)ss;
    size_t off = offsetof(struct sockaddr_un, sun_path), plen = 0;
    if ((size_t)len > off) plen = (size_t)len - off;
    if (plen > sizeof s->sun_path) plen = sizeof s->sun_path;
    if (plen > 0 && s->sun_path[0] != 0) plen = strnlen(s->sun_path, plen); /* pathname */
    h[0] = 1;
    out_put(h, 3);
    out_put(s->sun_path, plen);
#if defined(EC_VSOCK)
  } else if (ss->ss_family == AF_VSOCK && len >= (socklen_t)sizeof(struct ec_sockaddr_vm)) {
    const struct ec_sockaddr_vm *s = (const struct ec_sockaddr_vm *)ss;
    h[0] = 40;
    out_put(h, 3);
    out_u32(s->svm_cid);
    out_u32(s->svm_port);
#endif
  } else {
    out_put(h, 3); /* unknown family */
  }
}

static int set_cloexec_nonblock(int fd, int nonblock) {
  if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) return -1;
  if (nonblock) {
    int fl = fcntl(fd, F_GETFL);
    if (fl < 0 || fcntl(fd, F_SETFL, fl | O_NONBLOCK) != 0) return -1;
  }
  return 0;
}

static void no_sigpipe(int fd) {
#if defined(SO_NOSIGPIPE)
  int one = 1;
  setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof one);
#else
  (void)fd;
#endif
}

#if defined(MSG_NOSIGNAL)
#define EC_MSG_NOSIGNAL MSG_NOSIGNAL
#else
#define EC_MSG_NOSIGNAL 0
#endif

static int sock_type(int32_t type) { return type == 1 ? SOCK_STREAM : type == 2 ? SOCK_DGRAM : -1; }

/* family 4 IPv4, 6 IPv6, 1 Unix, 40 vsock (Linux); type 1 stream, 2 datagram. Close-on-exec, and
   non-blocking when nonblock != 0. */
EC_FN(int64_t, ec_sock_open, (int32_t family, int32_t type, int32_t nonblock)) {
  int dom = family == 4 ? AF_INET : family == 6 ? AF_INET6 : family == 1 ? AF_UNIX : -1;
#if defined(EC_VSOCK)
  if (family == 40) dom = AF_VSOCK;
#endif
  int ty = sock_type(type);
  if (dom < 0) return -EAFNOSUPPORT;
  if (ty < 0) return -EINVAL;
  ignore_sigpipe_once();
#if defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
  int fd = socket(dom, ty | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0), 0);
  if (fd < 0) return fail();
#else
  int fd = socket(dom, ty, 0);
  if (fd < 0) return fail();
  if (set_cloexec_nonblock(fd, nonblock) != 0) {
    int64_t r = fail();
    close(fd);
    return r;
  }
#endif
  no_sigpipe(fd);
  return fd;
}

/* A connected pair of Unix-domain sockets: out = two descriptors. */
EC_FN(int64_t, ec_sock_pair, (int32_t type)) {
  int ty = sock_type(type), p[2];
  out_len = 0;
  if (ty < 0) return -EINVAL;
  ignore_sigpipe_once();
#if defined(SOCK_CLOEXEC)
  if (socketpair(AF_UNIX, ty | SOCK_CLOEXEC, 0, p) != 0) return fail();
#else
  if (socketpair(AF_UNIX, ty, 0, p) != 0) return fail();
  if (set_cloexec_nonblock(p[0], 0) != 0 || set_cloexec_nonblock(p[1], 0) != 0) {
    int64_t r = fail();
    close(p[0]);
    close(p[1]);
    return r;
  }
#endif
  no_sigpipe(p[0]);
  no_sigpipe(p[1]);
  two_fds(p[0], p[1]);
  return 0;
}

/* in = address */
EC_FN(int64_t, ec_sock_bind, (int32_t fd)) {
  struct sockaddr_storage ss;
  socklen_t len = addr_get(in_bytes(), in_len, &ss);
  if (!len) return -EINVAL;
  return bind(fd, (struct sockaddr *)&ss, len) == 0 ? 0 : fail();
}

EC_FN(int64_t, ec_sock_listen, (int32_t fd, int32_t backlog)) {
  return listen(fd, backlog) == 0 ? 0 : fail();
}

/* The new connection's descriptor (close-on-exec, non-blocking if nonblock != 0); its peer
   address in out. EINTR is retried. */
EC_FN(int64_t, ec_sock_accept, (int32_t fd, int32_t nonblock)) {
  struct sockaddr_storage ss;
  socklen_t len;
  int c;
  out_len = 0;
  do {
    len = sizeof ss;
    memset(&ss, 0, sizeof ss);
#if defined(__linux__) || defined(EC_BSD)
    c = accept4(fd, (struct sockaddr *)&ss, &len, SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0));
#else
    c = accept(fd, (struct sockaddr *)&ss, &len);
#endif
  } while (c < 0 && errno == EINTR);
  if (c < 0) return fail();
#if !defined(__linux__) && !defined(EC_BSD)
  if (set_cloexec_nonblock(c, nonblock) != 0) {
    int64_t r = fail();
    close(c);
    return r;
  }
#endif
  no_sigpipe(c);
  addr_put(&ss, len);
  return c;
}

/* in = address. 0 when connected; -EINPROGRESS on a non-blocking socket (wait for
   writability, then ec_sock_error). A blocking connect interrupted by a signal is waited
   for here (it cannot be restarted). */
EC_FN(int64_t, ec_sock_connect, (int32_t fd)) {
  struct sockaddr_storage ss;
  socklen_t len = addr_get(in_bytes(), in_len, &ss);
  if (!len) return -EINVAL;
  if (connect(fd, (struct sockaddr *)&ss, len) == 0) return 0;
  if (errno != EINTR) return fail();
  struct pollfd pf = {fd, POLLOUT, 0};
  while (poll(&pf, 1, -1) < 0)
    if (errno != EINTR) return fail();
  int e = 0;
  socklen_t el = sizeof e;
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) != 0) return fail();
  return e ? -(int64_t)e : 0;
}

/* The socket's pending error (SO_ERROR, which clears it): 0 or -errno. How a non-blocking
   connect reports its outcome. */
EC_FN(int64_t, ec_sock_error, (int32_t fd)) {
  int e = 0;
  socklen_t el = sizeof e;
  if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &e, &el) != 0) return fail();
  return e ? -(int64_t)e : 0;
}

/* how: 0 reading, 1 writing, 2 both */
EC_FN(int64_t, ec_sock_shutdown, (int32_t fd, int32_t how)) {
  int h = how == 0 ? SHUT_RD : how == 1 ? SHUT_WR : how == 2 ? SHUT_RDWR : -1;
  if (h < 0) return -EINVAL;
  return shutdown(fd, h) == 0 ? 0 : fail();
}

/* One send(2) of in (never raises SIGPIPE): the count sent. */
EC_FN(int64_t, ec_sock_send, (int32_t fd)) {
  const unsigned char *b = in_bytes();
  ssize_t w;
  do w = send(fd, b, in_len, EC_MSG_NOSIGNAL); while (w < 0 && errno == EINTR);
  return w < 0 ? fail() : (int64_t)w;
}

/* One recv(2) of up to max bytes (at most EC_READ_MAX) into out; peek != 0 leaves them
   queued. 0 at end of stream. */
EC_FN(int64_t, ec_sock_recv, (int32_t fd, int64_t max, int32_t peek)) {
  out_len = 0;
  if (fd < 0 || max <= 0) return -EINVAL;
  size_t n = (size_t)(max < EC_READ_MAX ? max : EC_READ_MAX);
  reserve(&out_p, &out_cap, n + 1);
  ssize_t r;
  do r = recv(fd, out_p, n, peek ? MSG_PEEK : 0); while (r < 0 && errno == EINTR);
  if (r < 0) {
    out_p[0] = 0;
    return fail();
  }
  out_len = (size_t)r;
  out_p[out_len] = 0;
  return (int64_t)r;
}

/* in = address (addr_len bytes) then the datagram. The count sent. */
EC_FN(int64_t, ec_sock_sendto, (int32_t fd, int32_t addr_len)) {
  if (addr_len < 0 || (size_t)addr_len > in_len) return -EINVAL;
  const unsigned char *b = in_bytes();
  struct sockaddr_storage ss;
  socklen_t len = addr_get(b, (size_t)addr_len, &ss);
  if (!len) return -EINVAL;
  ssize_t w;
  do w = sendto(fd, b + addr_len, in_len - (size_t)addr_len, EC_MSG_NOSIGNAL, (struct sockaddr *)&ss, len);
  while (w < 0 && errno == EINTR);
  return w < 0 ? fail() : (int64_t)w;
}

/* One recvfrom(2) of up to max bytes: the count; out = 1 byte A, the sender's address (A
   bytes), the data. A datagram longer than max is truncated (the rest is dropped). */
EC_FN(int64_t, ec_sock_recvfrom, (int32_t fd, int64_t max)) {
  out_len = 0;
  if (fd < 0 || max <= 0) return -EINVAL;
  size_t n = (size_t)(max < EC_READ_MAX ? max : EC_READ_MAX);
  unsigned char *buf = malloc(n);
  if (!buf) return -ENOMEM;
  struct sockaddr_storage ss;
  socklen_t len;
  ssize_t r;
  do {
    len = sizeof ss;
    memset(&ss, 0, sizeof ss);
    r = recvfrom(fd, buf, n, 0, (struct sockaddr *)&ss, &len);
  } while (r < 0 && errno == EINTR);
  if (r < 0) {
    int64_t e = fail();
    free(buf);
    return e;
  }
  out_put("", 1);
  addr_put(&ss, len);
  out_p[0] = (unsigned char)(out_len - 1);
  out_put(buf, (size_t)r);
  free(buf);
  return (int64_t)r;
}

/* getsockname (peer == 0) or getpeername: the address into out. */
EC_FN(int64_t, ec_sock_name, (int32_t fd, int32_t peer)) {
  struct sockaddr_storage ss;
  socklen_t len = sizeof ss;
  memset(&ss, 0, sizeof ss);
  out_len = 0;
  if ((peer ? getpeername(fd, (struct sockaddr *)&ss, &len) : getsockname(fd, (struct sockaddr *)&ss, &len)) != 0)
    return fail();
  addr_put(&ss, len);
  return 0;
}

/* Eider option numbers -> (level, name). 0 if the system lacks the option. */
static int sockopt(int32_t opt, int *level, int *name) {
  *level = SOL_SOCKET;
  switch (opt) {
  case 1: *name = SO_REUSEADDR; return 1;
#if defined(SO_REUSEPORT)
  case 2: *name = SO_REUSEPORT; return 1;
#endif
  case 3: *level = IPPROTO_TCP; *name = TCP_NODELAY; return 1;
  case 4: *name = SO_KEEPALIVE; return 1;
  case 5: *name = SO_RCVBUF; return 1;
  case 6: *name = SO_SNDBUF; return 1;
  case 7: *level = IPPROTO_IPV6; *name = IPV6_V6ONLY; return 1;
  case 8: *name = SO_BROADCAST; return 1;
  case 9: *name = SO_RCVTIMEO; return 1;
  case 10: *name = SO_SNDTIMEO; return 1;
  default: return 0;
  }
}

/* Set option opt (ABI.md table) to value; 9/10 (timeouts) take milliseconds, 0 = none. */
EC_FN(int64_t, ec_sock_setopt, (int32_t fd, int32_t opt, int64_t value)) {
  int level, name;
  if (!sockopt(opt, &level, &name)) return opt == 2 ? -ENOPROTOOPT : -EINVAL;
  if (opt == 9 || opt == 10) {
    if (value < 0) return -EINVAL;
    struct timeval tv;
    tv.tv_sec = (time_t)(value / 1000);
    tv.tv_usec = (suseconds_t)((value % 1000) * 1000);
    return setsockopt(fd, level, name, &tv, sizeof tv) == 0 ? 0 : fail();
  }
  if (value < INT_MIN || value > INT_MAX) return -EINVAL;
  int v = (int)value;
  return setsockopt(fd, level, name, &v, sizeof v) == 0 ? 0 : fail();
}

/* The option's value (booleans 0/1 as the system reports them, sizes in bytes, timeouts in
   ms). */
EC_FN(int64_t, ec_sock_getopt, (int32_t fd, int32_t opt)) {
  int level, name;
  if (!sockopt(opt, &level, &name)) return opt == 2 ? -ENOPROTOOPT : -EINVAL;
  if (opt == 9 || opt == 10) {
    struct timeval tv;
    socklen_t l = sizeof tv;
    if (getsockopt(fd, level, name, &tv, &l) != 0) return fail();
    return (int64_t)tv.tv_sec * 1000 + (int64_t)tv.tv_usec / 1000;
  }
  int v = 0;
  socklen_t l = sizeof v;
  if (getsockopt(fd, level, name, &v, &l) != 0) return fail();
  return v;
}

// ---- DNS (ABI.md "Name resolution")

/* Resolver failures are -(EC_EAI_BASE + k), k indexing this table (0 unused). */
#define EC_EAI_BASE 1000000
static const int eai_codes[] = {0, EAI_NONAME, EAI_AGAIN, EAI_FAIL, EAI_FAMILY, EAI_SOCKTYPE,
                                EAI_SERVICE, EAI_MEMORY, EAI_BADFLAGS, EAI_OVERFLOW};
#define EAI_COUNT (sizeof eai_codes / sizeof eai_codes[0])

static const char *resolver_text(int64_t e) {
  int64_t k = -e - EC_EAI_BASE;
  return k >= 1 && k < (int64_t)EAI_COUNT ? gai_strerror(eai_codes[k]) : "unknown error";
}

static int64_t eai_status(int e) {
  if (e == EAI_SYSTEM) return fail();
#if defined(EAI_NODATA) && EAI_NODATA != EAI_NONAME
  if (e == EAI_NODATA) e = EAI_NONAME;
#endif
#if defined(EAI_ADDRFAMILY) && EAI_ADDRFAMILY != EAI_NONAME
  if (e == EAI_ADDRFAMILY) e = EAI_NONAME;
#endif
  for (size_t k = 1; k < EAI_COUNT; k++)
    if (eai_codes[k] == e) return -(int64_t)(EC_EAI_BASE + k);
  return -(int64_t)(EC_EAI_BASE + 3); /* EAI_FAIL */
}

/* in = host NUL service (either may be empty). family 0 any, 4, 6; socktype 0 any, 1 stream,
   2 datagram; flags 1 passive, 2 numeric host only, 4 address-config. The number of results;
   out = per result: 1 byte socktype (1/2/0 other), 1 byte A, the address (A bytes). */
/* The getaddrinfo hints for (family, socktype, flags) of ec_dns_lookup; 0, or -EINVAL. */
static int dns_hints(struct addrinfo *hints, int32_t family, int32_t socktype, int32_t flags) {
  memset(hints, 0, sizeof *hints);
  hints->ai_family = family == 0 ? AF_UNSPEC : family == 4 ? AF_INET : family == 6 ? AF_INET6 : -1;
  hints->ai_socktype = socktype == 0 ? 0 : sock_type(socktype);
  if (hints->ai_family == -1 || hints->ai_socktype < 0 || flags < 0 || flags > 7) return -EINVAL;
  if (flags & 1) hints->ai_flags |= AI_PASSIVE;
  if (flags & 2) hints->ai_flags |= AI_NUMERICHOST;
  if (flags & 4) hints->ai_flags |= AI_ADDRCONFIG;
  return 0;
}

/* The records of a getaddrinfo result into out; their number. */
static int64_t dns_collect(struct addrinfo *res) {
  int64_t count = 0;
  for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
    if (ai->ai_family != AF_INET && ai->ai_family != AF_INET6) continue;
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof ss);
    size_t l = (size_t)ai->ai_addrlen < sizeof ss ? (size_t)ai->ai_addrlen : sizeof ss;
    memcpy(&ss, ai->ai_addr, l);
    unsigned char h[2] = {(unsigned char)(ai->ai_socktype == SOCK_STREAM ? 1 : ai->ai_socktype == SOCK_DGRAM ? 2 : 0), 0};
    size_t at = out_len;
    out_put(h, 2);
    addr_put(&ss, (socklen_t)l);
    out_p[at + 1] = (unsigned char)(out_len - at - 2);
    count++;
  }
  return count;
}

EC_FN(int64_t, ec_dns_lookup, (int32_t family, int32_t socktype, int32_t flags)) {
  struct addrinfo hints, *res = NULL;
  if (dns_hints(&hints, family, socktype, flags) != 0) return -EINVAL;
  const char *host = arg(0), *serv = arg(1);
  if (host && !*host) host = NULL;
  if (serv && !*serv) serv = NULL;
  out_len = 0;
  int e = getaddrinfo(host, serv, &hints, &res);
  if (e != 0) return eai_status(e);
  int64_t count = dns_collect(res);
  freeaddrinfo(res);
  return count;
}

/* ---- name resolution with a deadline (decision C879). getaddrinfo can't be interrupted, so a
   lookup that must be abandoned at a deadline runs on a thread of its own: ec_dns_start starts
   it, its read end becomes readable when it is done (the caller waits for that with
   ec_fd_wait, which parks a task), ec_dns_finish collects the result, ec_dns_cancel lets go of
   a lookup nobody waits for any more: the thread then frees it when getaddrinfo returns. */
typedef struct dns_job {
  char *host, *serv;
  struct addrinfo hints, *res;
  int e, rfd, wfd, hold;
  atomic_int state; /* 0 running, 1 done, 2 abandoned */
} dns_job;
#define DNS_JOBS 64
static dns_job *dns_jobs[DNS_JOBS];
static pthread_mutex_t dns_mu = PTHREAD_MUTEX_INITIALIZER;

static void dns_job_free(dns_job *j) {
  if (j->res) freeaddrinfo(j->res);
  free(j->host);
  free(j->serv);
  close(j->rfd);
  close(j->wfd);
  free(j);
}

static void *dns_thread(void *p) {
  dns_job *j = p;
  /* the test hook (ec_dns_start flags 64): the lookup waits for the caller to let go of the job
     (ec_dns_cancel), not for a time, so a test that expects it to be still running does not depend
     on how long a descheduled thread takes (#210); a minute at most, if the caller never does */
  for (int i = 0; j->hold && i < 60000 && atomic_load(&j->state) != 2; i++) {
    struct timespec t = {0, 1000000L};
    nanosleep(&t, NULL);
  }
  j->e = getaddrinfo(j->host, j->serv, &j->hints, &j->res);
  /* signal first: after the state changes to done the caller may free the job */
  char b = 1;
  ssize_t w = write(j->wfd, &b, 1);
  (void)w;
#ifdef EI_CORE_TEST_HOOKS
  /* test hook (tests/core/os_test.c, "a lookup whose thread is slow to publish"): the thread is descheduled between the byte
     and the state change, as on a busy machine */
  { struct timespec d = {0, 30000000L}; nanosleep(&d, NULL); }
#endif
  int running = 0;
  if (!atomic_compare_exchange_strong(&j->state, &running, 1)) dns_job_free(j); /* abandoned */
  return NULL;
}

/* in[0] host, in[1] service; family, socktype, flags as ec_dns_lookup (flags 64: the thread does not
   resolve until the job is cancelled, so tests can pass a deadline). A job number (> 0), or -errno. */
EC_FN(int64_t, ec_dns_start, (int32_t family, int32_t socktype, int32_t flags)) {
  dns_job *j = calloc(1, sizeof *j);
  if (!j) return -ENOMEM;
  int hold = (flags & 64) != 0;
  int64_t r = dns_hints(&j->hints, family, socktype, flags & ~64);
  const char *host = arg(0), *serv = arg(1);
  if (r == 0) {
    j->host = host && *host ? strdup(host) : NULL;
    j->serv = serv && *serv ? strdup(serv) : NULL;
    if ((host && *host && !j->host) || (serv && *serv && !j->serv)) r = -ENOMEM;
  }
  int p[2] = {-1, -1};
  if (r == 0 && (cloexec_pipe(p) != 0 || set_cloexec_nonblock(p[0], 1) != 0 || set_cloexec_nonblock(p[1], 1) != 0)) r = fail();
  j->rfd = p[0];
  j->wfd = p[1];
  j->hold = hold;
  int slot = -1;
  if (r == 0) {
    pthread_mutex_lock(&dns_mu);
    for (int i = 0; i < DNS_JOBS && slot < 0; i++)
      if (!dns_jobs[i]) slot = i;
    if (slot >= 0) dns_jobs[slot] = j;
    pthread_mutex_unlock(&dns_mu);
    if (slot < 0) r = -EMFILE;
  }
  if (r == 0) {
    pthread_t th;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    int pe = pthread_create(&th, &at, dns_thread, j);
    pthread_attr_destroy(&at);
    if (pe != 0) {
      pthread_mutex_lock(&dns_mu);
      dns_jobs[slot] = NULL;
      pthread_mutex_unlock(&dns_mu);
      r = -pe;
    }
  }
  if (r != 0) {
    if (p[0] >= 0) close(p[0]);
    if (p[1] >= 0) close(p[1]);
    free(j->host);
    free(j->serv);
    free(j);
    return r;
  }
  return slot + 1;
}

/* Takes job out of the table: its record, or NULL for a number that is no job. */
static dns_job *dns_take(int64_t job) {
  if (job < 1 || job > DNS_JOBS) return NULL;
  pthread_mutex_lock(&dns_mu);
  dns_job *j = dns_jobs[job - 1];
  pthread_mutex_unlock(&dns_mu);
  return j;
}

static void dns_untable(int64_t job) {
  pthread_mutex_lock(&dns_mu);
  dns_jobs[job - 1] = NULL;
  pthread_mutex_unlock(&dns_mu);
}

/* The descriptor to wait on (readable once the lookup is done), or -EINVAL. */
EC_FN(int64_t, ec_dns_job_fd, (int64_t job)) {
  dns_job *j = dns_take(job);
  return j ? j->rfd : -EINVAL;
}

/* The result of a finished lookup, as ec_dns_lookup gives it (the number of records in out, or a
   resolver status), and the job is gone; -EAGAIN while it still runs (the job stays). */
EC_FN(int64_t, ec_dns_finish, (int64_t job)) {
  dns_job *j = dns_take(job);
  if (!j) return -EINVAL;
  for (int i = 0; i < 2000 && atomic_load(&j->state) == 0; i++) sched_yield();
  if (atomic_load(&j->state) == 0) {
    /* The thread writes the byte to the pipe BEFORE it publishes the state ("signal first": after the state changes the caller
       may free the job), so a caller woken by the byte can get here first. If the byte is there the thread has answered and
       is only about to publish: wait for it (a descheduled thread on a busy machine takes milliseconds; giving up after 2000
       yields returned -EAGAIN, "cannot resolve localhost: Resource temporarily unavailable"). With no byte the lookup is still
       running: -EAGAIN at once, as the contract says. */
    struct pollfd pf = {j->rfd, POLLIN, 0};
    if (poll(&pf, 1, 0) == 1 && (pf.revents & POLLIN)) {
      for (int i = 0; i < 20000 && atomic_load(&j->state) == 0; i++) {
        struct timespec t = {0, 100000L}; /* 20000 x 100 us: 2 s at most */
        nanosleep(&t, NULL);
      }
    }
    if (atomic_load(&j->state) == 0) return -EAGAIN;
  }
  dns_untable(job);
  out_len = 0;
  int64_t r = j->e != 0 ? eai_status(j->e) : dns_collect(j->res);
  dns_job_free(j);
  return r;
}

/* Lets go of a lookup: the thread frees it if it is still running. 0, or -EINVAL. */
EC_FN(int64_t, ec_dns_cancel, (int64_t job)) {
  dns_job *j = dns_take(job);
  if (!j) return -EINVAL;
  dns_untable(job);
  int running = 0;
  if (!atomic_compare_exchange_strong(&j->state, &running, 2)) dns_job_free(j);
  return 0;
}

/* in = address. flags 1 numeric host, 2 numeric service, 4 name required, 8 datagram
   service. out = host NUL service. */
EC_FN(int64_t, ec_dns_reverse, (int32_t flags)) {
  struct sockaddr_storage ss;
  socklen_t len = addr_get(in_bytes(), in_len, &ss);
  out_len = 0;
  if (!len || flags < 0 || flags > 15) return -EINVAL;
  int f = 0;
  if (flags & 1) f |= NI_NUMERICHOST;
  if (flags & 2) f |= NI_NUMERICSERV;
  if (flags & 4) f |= NI_NAMEREQD;
  if (flags & 8) f |= NI_DGRAM;
  char host[1025], serv[32];
  int e = getnameinfo((struct sockaddr *)&ss, len, host, sizeof host, serv, sizeof serv, f);
  if (e != 0) return eai_status(e);
  out_put(host, strlen(host) + 1);
  out_put(serv, strlen(serv));
  return 0;
}

/* Blocking calls of a task (core/RUNTIME.md "Tasks"): the runtime's scheduler registers these
   when it starts; a call made in a task parks the task instead of blocking its thread. A hook
   answers EC_NOT_A_TASK when the caller is not a task (the core then blocks as usual), so the
   core knows nothing about the scheduler and a program without one never sets the hook. */
#define EC_NOT_A_TASK INT64_MIN
typedef struct {
  int64_t (*fd_wait)(int32_t fd, int32_t interest, int64_t timeout_ns);
  int64_t (*sleep_ns)(int64_t ns);
  int64_t (*fd_wait2)(int32_t fd, int32_t interest, int32_t fd2, int32_t interest2, int64_t timeout_ns);
  int64_t (*wait_ev)(int32_t fd, int32_t interest, int64_t parker, int64_t timeout_ns);
  void (*dump)(void);
  int (*in_task)(void); /* whether the caller is a task (its file operations then go through io_uring) */
} ec_block_ops;
_Atomic(const ec_block_ops *) ec_block_hook;

/* Waits are in nanoseconds inside the core (< 0 forever, 0 not at all); the functions of the
   ABI that take milliseconds convert (#53: a deadline is honoured to the clock's resolution,
   not the millisecond's). */
static int64_t ms_to_ns(int64_t ms) { return ms < 0 ? -1 : ms > INT64_MAX / 1000000 ? INT64_MAX : ms * 1000000; }

/* Nanoseconds on the monotonic clock (for the deadline of a wait that is resumed). */
static int64_t mono_ns(void) {
  struct timespec t;
  if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return 0;
  return (int64_t)t.tv_sec * 1000000000 + (int64_t)t.tv_nsec;
}

/* When a wait of timeout_ns that starts now ends (INT64_MAX: too far to count), and what is
   left of it for one system call: -1 forever, else at most an hour (the caller waits again
   until `end`), so the seconds fit a 32-bit time_t. */
#define EC_WAIT_CHUNK_NS 3600000000000
static int64_t wait_end(int64_t timeout_ns) {
  if (timeout_ns <= 0) return 0;
  int64_t now = mono_ns();
  return timeout_ns > INT64_MAX - now ? INT64_MAX : now + timeout_ns;
}
static int64_t wait_left(int64_t timeout_ns, int64_t end) {
  if (timeout_ns < 0) return -1;
  if (timeout_ns == 0) return 0;
  int64_t d = end - mono_ns();
  return d < 0 ? 0 : d > EC_WAIT_CHUNK_NS ? EC_WAIT_CHUNK_NS : d;
}

/* poll(2) with the timeout in nanoseconds (< 0 forever): ppoll where the system has it, else
   poll with the milliseconds rounded up, so that a wait never ends early. One system call. */
static int poll_ns(struct pollfd *p, nfds_t n, int64_t ns) {
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__)
  struct timespec ts = {(time_t)(ns < 0 ? 0 : ns / 1000000000), (long)(ns < 0 ? 0 : ns % 1000000000)};
  return ppoll(p, n, ns < 0 ? NULL : &ts, NULL);
#else
  int64_t ms = ns < 0 ? -1 : ns / 1000000 + (ns % 1000000 != 0);
  return poll(p, n, ms > INT_MAX ? INT_MAX : (int)ms);
#endif
}

// ---- readiness (ABI.md "Readiness")

#define EC_POLL_MAX 1024

#if defined(EC_EPOLL) || defined(EC_KQUEUE)
/* One event record into out: token (8 bytes LE), flags (4), 4 zero bytes. */
static void event_put(uint64_t token, uint32_t flags) {
  out_u64(token);
  out_u32(flags);
  out_u32(0);
}
#endif

#if defined(EC_KQUEUE)
#if defined(__NetBSD__) && defined(__NetBSD_Version__) && __NetBSD_Version__ < 1000000000
#define EC_UDATA(t) ((intptr_t)(t))
#else
#define EC_UDATA(t) ((void *)(uintptr_t)(t))
#endif
#if defined(EV_DISPATCH)
#define EC_EV_ONESHOT EV_DISPATCH /* like EPOLLONESHOT: disabled, not deleted, after one event */
#else
#define EC_EV_ONESHOT EV_ONESHOT
#endif
#endif

/* A new poller (epoll or kqueue descriptor, close-on-exec). */
EC_FN(int64_t, ec_poll_new, (void)) {
#if defined(EC_EPOLL)
  int fd = epoll_create1(EPOLL_CLOEXEC);
  return fd < 0 ? fail() : fd;
#elif defined(EC_KQUEUE)
  int fd = kqueue();
  if (fd < 0) return fail();
  if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0) {
    int64_t r = fail();
    close(fd);
    return r;
  }
  return fd;
#else
  return -ENOSYS;
#endif
}

/* op 0 add, 1 modify, 2 remove fd. interest: 1 readable, 2 writable, 4 edge-triggered,
   8 one-shot (disarmed after one event until modified). token comes back with its events. */
EC_FN(int64_t, ec_poll_ctl, (int32_t pfd, int32_t op, int32_t fd, int32_t interest, int64_t token)) {
  if (op < 0 || op > 2 || interest < 0 || interest > 15) return -EINVAL;
#if defined(EC_EPOLL)
  struct epoll_event ev;
  memset(&ev, 0, sizeof ev);
  if (interest & 1) ev.events |= EPOLLIN | EPOLLRDHUP;
  if (interest & 2) ev.events |= EPOLLOUT;
  if (interest & 4) ev.events |= EPOLLET;
  if (interest & 8) ev.events |= EPOLLONESHOT;
  ev.data.u64 = (uint64_t)token;
  int o = op == 0 ? EPOLL_CTL_ADD : op == 1 ? EPOLL_CTL_MOD : EPOLL_CTL_DEL;
  return epoll_ctl(pfd, o, fd, &ev) == 0 ? 0 : fail();
#elif defined(EC_KQUEUE)
  /* one filter per direction: added when wanted, deleted (if present) otherwise */
  struct kevent ch[2], res[2];
  unsigned short add = (unsigned short)(EV_ADD | EV_ENABLE | EV_RECEIPT | (interest & 4 ? EV_CLEAR : 0) |
                                        (interest & 8 ? EC_EV_ONESHOT : 0));
  const short filt[2] = {EVFILT_READ, EVFILT_WRITE};
  for (int i = 0; i < 2; i++) {
    int want = op != 2 && (interest & (1 << i));
    EV_SET(&ch[i], (uintptr_t)fd, filt[i], want ? add : (unsigned short)(EV_DELETE | EV_RECEIPT), 0, 0, EC_UDATA(token));
  }
  int n = kevent(pfd, ch, 2, res, 2, NULL);
  if (n < 0) return fail();
  for (int i = 0; i < n; i++) {
    if (!(res[i].flags & EV_ERROR) || res[i].data == 0) continue;
    int bit = res[i].filter == EVFILT_READ ? 1 : 2;
    int deleting = op == 2 || !(interest & bit);
    if (deleting && res[i].data == ENOENT) continue; /* a filter that wasn't there */
    return -(int64_t)res[i].data;
  }
  return 0;
#else
  (void)pfd; (void)fd; (void)token;
  return -ENOSYS;
#endif
}

/* Wait up to timeout_ms (< 0 forever, 0 don't wait) for at most max events: their number;
   out = that many 16-byte records (event_put). flags: 1 readable, 2 writable, 4 error,
   8 hang-up, 16 the peer finished sending. A signal ends the wait early: what is ready then
   (the signal pipe, if the signal is watched) is collected without waiting again. */
/* The thread-local state a poll uses (out, errno) is touched only here and in poll_collect, never
   in the function that parks: a task resumes on another thread, and a thread-local address
   computed before the park (AArch64 keeps the thread pointer in a register, x86-64 compilers
   keep a computed address) would write the buffer of the thread it left (#204,
   docs/design/lightweight-tasks.md "Thread-locals across a park"). */
EC_NOINLINE static void out_reset(void) { out_len = 0; }
__attribute__((noinline)) static int64_t poll_collect(int32_t pfd, int m, int64_t t);

#if defined(EC_EPOLL)
/* epoll_wait with the timeout in nanoseconds (< 0 forever): epoll_pwait2 where the kernel has it
   (Linux 5.11; called by number, so the C library need not know it), else, and where a seccomp
   filter refuses it, epoll_wait with the milliseconds rounded up. */
static int ep_wait_ns(int ep, struct epoll_event *ev, int m, int64_t ns) {
  if (ns <= 0) return epoll_wait(ep, ev, m, ns < 0 ? -1 : 0);
#if defined(SYS_epoll_pwait2)
  static atomic_int no_pwait2;
  if (!atomic_load_explicit(&no_pwait2, memory_order_relaxed)) {
    struct {
      int64_t sec, nsec; /* the kernel's timespec: two 64-bit fields on every architecture */
    } ts = {ns / 1000000000, ns % 1000000000};
    long n = syscall(SYS_epoll_pwait2, ep, ev, m, &ts, NULL, (size_t)8);
    if (n >= 0 || (errno != ENOSYS && errno != EPERM)) return (int)n;
    atomic_store_explicit(&no_pwait2, 1, memory_order_relaxed);
  }
#endif
  int64_t ms = ns / 1000000 + (ns % 1000000 != 0);
  return epoll_wait(ep, ev, m, ms > INT_MAX ? INT_MAX : (int)ms);
}
#endif

/* ec_poll_wait with the timeout in nanoseconds. */
EC_FN(int64_t, ec_poll_wait_ns, (int32_t pfd, int32_t max, int64_t timeout_ns)) {
  out_reset();
  if (max <= 0) return -EINVAL;
  int m = max < EC_POLL_MAX ? max : EC_POLL_MAX;
  int64_t t = timeout_ns < 0 ? -1 : timeout_ns;
  if (t != 0) {
    /* a task waits on the poller's own descriptor (it is readable while events are pending), so
       the worker is free meanwhile; what is ready is then collected without waiting */
    const ec_block_ops *blk = atomic_load(&ec_block_hook);
    if (blk) {
      int64_t r = blk->fd_wait(pfd, 1, t);
      if (r != EC_NOT_A_TASK) {
        if (r < 0) return r;
        t = 0;
      }
    }
  }
  return poll_collect(pfd, m, t);
}

EC_FN(int64_t, ec_poll_wait, (int32_t pfd, int32_t max, int64_t timeout_ms)) {
  return ec_poll_wait_ns(pfd, max, ms_to_ns(timeout_ms));
}

__attribute__((noinline)) static int64_t poll_collect(int32_t pfd, int m, int64_t t) {
  out_len = 0; /* a task that parked is on another thread now: this is that thread's buffer */
#if defined(EC_EPOLL)
  struct epoll_event *ev = malloc((size_t)m * sizeof *ev);
  if (!ev) return -ENOMEM;
  int n = ep_wait_ns(pfd, ev, m, t);
  if (n < 0 && errno == EINTR) n = epoll_wait(pfd, ev, m, 0); /* collect, don't wait again */
  if (n < 0) {
    int64_t r = errno == EINTR ? 0 : fail();
    free(ev);
    return r;
  }
  for (int i = 0; i < n; i++) {
    uint32_t e = ev[i].events, f = 0;
    if (e & EPOLLIN) f |= 1;
    if (e & EPOLLOUT) f |= 2;
    if (e & EPOLLERR) f |= 4;
    if (e & EPOLLHUP) f |= 8;
    if (e & EPOLLRDHUP) f |= 16;
    event_put(ev[i].data.u64, f);
  }
  free(ev);
  return n;
#elif defined(EC_KQUEUE)
  struct kevent *ev = malloc((size_t)m * sizeof *ev);
  if (!ev) return -ENOMEM;
  if (t > EC_WAIT_CHUNK_NS) t = EC_WAIT_CHUNK_NS; /* a wait may end with no events */
  struct timespec ts = {(time_t)(t < 0 ? 0 : t / 1000000000), (long)(t < 0 ? 0 : t % 1000000000)};
  int n = kevent(pfd, NULL, 0, ev, m, t < 0 ? NULL : &ts);
  if (n < 0 && errno == EINTR) {
    struct timespec zero = {0, 0};
    n = kevent(pfd, NULL, 0, ev, m, &zero); /* collect, don't wait again */
  }
  if (n < 0) {
    int64_t r = errno == EINTR ? 0 : fail();
    free(ev);
    return r;
  }
  for (int i = 0; i < n; i++) {
    uint32_t f = 0;
    int eof = (ev[i].flags & EV_EOF) != 0;
    if (ev[i].filter == EVFILT_READ) f |= eof ? 1u | 16u : 1u;
    if (ev[i].filter == EVFILT_WRITE) f |= eof ? 2u | 8u : 2u;
    if (eof && ev[i].fflags != 0) f |= 4u; /* fflags: the socket error */
    if (ev[i].flags & EV_ERROR) f |= 4u;
    event_put((uint64_t)(uintptr_t)ev[i].udata, f);
  }
  free(ev);
  return n;
#else
  (void)pfd;
  (void)m;
  (void)t;
  return -ENOSYS;
#endif
}

/* A cross-thread wakeup: out = read end, write end (one eventfd on Linux, so both are the
   same descriptor; a pipe elsewhere). Both non-blocking and close-on-exec. Register the read
   end with a poller; ec_waker_wake makes it readable; drain it with ec_read_fd. */
EC_FN(int64_t, ec_waker_new, (void)) {
  out_len = 0;
#if defined(__linux__)
  int fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (fd < 0) return fail();
  two_fds(fd, fd);
#else
  int p[2];
  if (cloexec_pipe(p) != 0) return fail();
  if (set_cloexec_nonblock(p[0], 1) != 0 || set_cloexec_nonblock(p[1], 1) != 0) {
    int64_t r = fail();
    close(p[0]);
    close(p[1]);
    return r;
  }
  two_fds(p[0], p[1]);
#endif
  return 0;
}

/* Make the waker readable. Async-signal-safe; a wake already pending is not an error. */
EC_FN(int64_t, ec_waker_wake, (int32_t wfd)) {
#if defined(__linux__)
  uint64_t one = 1;
  ssize_t w;
  do w = write(wfd, &one, sizeof one); while (w < 0 && errno == EINTR);
#else
  unsigned char one = 1;
  ssize_t w;
  do w = write(wfd, &one, 1); while (w < 0 && errno == EINTR);
#endif
  if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return fail();
  return 0;
}

// ---- parkers (ABI.md "Parkers")

/* A Parker is a table entry named by a generation-checked handle (like the atomic cells): a
   permit that one unpark leaves and one park takes, and at most one waiter. A thread waits on
   its own thread-local waker; a task's wait is a record in the scheduler, attached through
   ec_pk_attach (the scheduler's side of this protocol, core/RUNTIME.md "Tasks"). An entry is
   guarded by one of a few stripe mutexes, held while the waiter is woken, so a waiter that
   detaches (under the same mutex) is never woken afterwards and its record can go. */
#define PK_STRIPES 128
#define PK_CHUNK 4096
#define PK_CHUNKS 1024 /* 4M parkers */
#define PK_FLAG 0x100  /* the parker was unparked (in the result of a wait) */
typedef struct {
  void *waiter;
  void (*wake)(void *);
  uint32_t gen, next;
  uint8_t used, permit;
} pk_ent;
static _Atomic(pk_ent *) pk_tab[PK_CHUNKS];
static pthread_mutex_t pk_stripe[PK_STRIPES];
static pthread_mutex_t pk_glob = PTHREAD_MUTEX_INITIALIZER;
static _Atomic uint32_t pk_n; /* entries made; those up to here have a chunk */
static uint32_t pk_free;      /* the free list (entry numbers), under pk_glob */
static pthread_once_t pk_once = PTHREAD_ONCE_INIT;

static void pk_reinit(void) {
  for (int i = 0; i < PK_STRIPES; i++) pthread_mutex_init(&pk_stripe[i], NULL);
}

static void pk_atfork_child(void) {
  pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
  pk_glob = m;
  pk_reinit();
  /* the waiters were threads and tasks of the parent: none of them exists here */
  uint32_t n = atomic_load(&pk_n);
  for (uint32_t i = 1; i <= n; i++) {
    pk_ent *c = atomic_load(&pk_tab[(i - 1) / PK_CHUNK]);
    c[(i - 1) % PK_CHUNK].waiter = NULL;
  }
}

static void pk_init(void) {
  pk_reinit();
  pthread_atfork(NULL, NULL, pk_atfork_child);
}

static pk_ent *pk_at(uint32_t idx) { return &atomic_load_explicit(&pk_tab[(idx - 1) / PK_CHUNK], memory_order_acquire)[(idx - 1) % PK_CHUNK]; }

/* The entry of handle h with its stripe locked (*mp), or NULL for a handle that is not (or no
   longer) a parker. */
static pk_ent *pk_lock(int64_t h, pthread_mutex_t **mp) {
  if (h <= 0) return NULL;
  uint32_t idx = (uint32_t)(uint64_t)h, gen = (uint32_t)((uint64_t)h >> 32);
  if (idx == 0 || idx > atomic_load(&pk_n)) return NULL;
  pk_ent *e = pk_at(idx);
  pthread_mutex_t *m = &pk_stripe[(idx - 1) % PK_STRIPES];
  pthread_mutex_lock(m);
  if (!e->used || e->gen != gen) {
    pthread_mutex_unlock(m);
    return NULL;
  }
  *mp = m;
  return e;
}

/* A new parker: its handle (> 0), or -errno. */
EC_FN(int64_t, ec_parker_new, (void)) {
  pthread_once(&pk_once, pk_init);
  pthread_mutex_lock(&pk_glob);
  uint32_t idx = pk_free;
  if (idx) {
    pk_free = pk_at(idx)->next;
  } else {
    uint32_t n = atomic_load(&pk_n);
    if (n >= (uint32_t)PK_CHUNK * PK_CHUNKS) {
      pthread_mutex_unlock(&pk_glob);
      return -EMFILE;
    }
    if (n % PK_CHUNK == 0) {
      pk_ent *c = calloc(PK_CHUNK, sizeof *c);
      if (!c) {
        pthread_mutex_unlock(&pk_glob);
        return -ENOMEM;
      }
      atomic_store_explicit(&pk_tab[n / PK_CHUNK], c, memory_order_release);
    }
    idx = n + 1;
    atomic_store(&pk_n, idx);
  }
  pthread_mutex_unlock(&pk_glob);
  pk_ent *e = pk_at(idx);
  pthread_mutex_t *m = &pk_stripe[(idx - 1) % PK_STRIPES];
  pthread_mutex_lock(m);
  e->used = 1;
  e->permit = 0;
  e->waiter = NULL;
  if (e->gen == 0) e->gen = 1;
  int64_t h = (int64_t)(((uint64_t)e->gen << 32) | idx);
  pthread_mutex_unlock(m);
  return h;
}

EC_FN(int64_t, ec_parker_close, (int64_t h)) {
  pthread_mutex_t *m;
  pk_ent *e = pk_lock(h, &m);
  if (!e) return -EBADF;
  uint32_t idx = (uint32_t)(uint64_t)h;
  e->used = 0;
  e->waiter = NULL;
  e->permit = 0;
  e->gen = (e->gen + 1) & 0x7fffffffu;
  if (e->gen == 0) e->gen = 1;
  pthread_mutex_unlock(m);
  pthread_mutex_lock(&pk_glob);
  e->next = pk_free;
  pk_free = idx;
  pthread_mutex_unlock(&pk_glob);
  return 0;
}

/* Leaves a permit and wakes the waiter, if there is one. A handle that is closed is ignored. */
EC_FN(int64_t, ec_parker_unpark, (int64_t h)) {
  pthread_mutex_t *m;
  pk_ent *e = pk_lock(h, &m);
  if (!e) return -EBADF;
  e->permit = 1;
  if (e->waiter) e->wake(e->waiter);
  pthread_mutex_unlock(m);
  return 0;
}

/* Takes the permit away without waiting. */
EC_FN(int64_t, ec_parker_clear, (int64_t h)) {
  pthread_mutex_t *m;
  pk_ent *e = pk_lock(h, &m);
  if (!e) return -EBADF;
  e->permit = 0;
  pthread_mutex_unlock(m);
  return 0;
}

/* The scheduler's side: attach a waiter record (and the function that completes it) to the
   parker, unless a permit is there (taken: 1). detach removes it (taking the permit if the
   wait ended by it: consume) and says whether a permit is there. */
int64_t ec_pk_attach(int64_t h, void *waiter, void (*wake)(void *)) {
  pthread_mutex_t *m;
  pk_ent *e = pk_lock(h, &m);
  if (!e) return -EBADF;
  if (e->permit) {
    e->permit = 0;
    pthread_mutex_unlock(m);
    return 1;
  }
  e->waiter = waiter;
  e->wake = wake;
  pthread_mutex_unlock(m);
  return 0;
}

int64_t ec_pk_detach(int64_t h, int consume) {
  pthread_mutex_t *m;
  pk_ent *e = pk_lock(h, &m);
  if (!e) return 0;
  e->waiter = NULL;
  int got = e->permit;
  if (got && consume) e->permit = 0;
  pthread_mutex_unlock(m);
  return got;
}

/* A thread's own waker, made when it first waits for a descriptor and a parker at once (where
   PK_COND is not defined: when it first parks). */
typedef struct {
  int r, w;
} pk_waker;
static pthread_key_t pk_key;
static pthread_once_t pk_key_once = PTHREAD_ONCE_INIT;

static void pk_waker_free(void *p) {
  pk_waker *k = p;
  if (k->r >= 0) close(k->r);
  if (k->w >= 0 && k->w != k->r) close(k->w);
  free(k);
}
static void pk_key_make(void) { pthread_key_create(&pk_key, pk_waker_free); }

static pk_waker *pk_thread_waker(void) {
  pthread_once(&pk_key_once, pk_key_make);
  pk_waker *k = pthread_getspecific(pk_key);
  if (k) return k;
  k = malloc(sizeof *k);
  if (!k) { /* (malloc need not set errno) */
    errno = ENOMEM;
    return NULL;
  }
#if defined(__linux__)
  k->r = k->w = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (k->r < 0) {
    int e = errno;
    free(k);
    errno = e;
    return NULL;
  }
#else
  int p[2];
  if (cloexec_pipe(p) != 0) {
    int e = errno;
    free(k);
    errno = e;
    return NULL;
  }
  if (set_cloexec_nonblock(p[0], 1) != 0 || set_cloexec_nonblock(p[1], 1) != 0) {
    int e = errno;
    close(p[0]);
    close(p[1]);
    free(k);
    errno = e;
    return NULL;
  }
  k->r = p[0];
  k->w = p[1];
#endif
  pthread_setspecific(pk_key, k);
  return k;
}

static void pk_wake_fd(void *w) { ec_waker_wake((int32_t)(intptr_t)w); }

static int64_t poll_flags(short revents);

#if !defined(__APPLE__)
/* A thread that waits for a parker alone waits on a condition variable: it needs no descriptor, so a
   process that has none left can still wait (#302). The record is on the waiter's stack: the wake
   runs with the parker's stripe locked, and ec_pk_detach takes that lock, so none is running once
   detach has returned. (macOS has no condition variable on the monotonic clock: the pipe below.) */
#define PK_COND 1
typedef struct {
  pthread_mutex_t mu;
  pthread_cond_t cv;
  int woken;
} pk_cond;

static void pk_wake_cond(void *w) {
  pk_cond *k = w;
  pthread_mutex_lock(&k->mu);
  k->woken = 1;
  pthread_cond_signal(&k->cv);
  pthread_mutex_unlock(&k->mu);
}

static int64_t pk_wait_cond(int64_t h, int64_t timeout_ns) {
  pk_cond k;
  pthread_condattr_t a;
  int e = pthread_condattr_init(&a);
  if (e) return -(int64_t)e;
  e = pthread_condattr_setclock(&a, CLOCK_MONOTONIC);
  if (!e) e = pthread_cond_init(&k.cv, &a);
  pthread_condattr_destroy(&a);
  if (e) return -(int64_t)e;
  e = pthread_mutex_init(&k.mu, NULL);
  if (e) {
    pthread_cond_destroy(&k.cv);
    return -(int64_t)e;
  }
  k.woken = 0;
  int64_t got = ec_pk_attach(h, &k, pk_wake_cond);
  if (got == 0) {
    int64_t end = wait_end(timeout_ns);
    struct timespec ts;
    ts.tv_sec = (time_t)(end / 1000000000);
    ts.tv_nsec = (long)(end % 1000000000);
    pthread_mutex_lock(&k.mu);
    while (!k.woken) {
      if (timeout_ns < 0) pthread_cond_wait(&k.cv, &k.mu);
      else if (pthread_cond_timedwait(&k.cv, &k.mu, &ts) == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&k.mu);
    got = ec_pk_detach(h, 1);
  }
  pthread_mutex_destroy(&k.mu);
  pthread_cond_destroy(&k.cv);
  if (got < 0) return got;
  return got ? PK_FLAG : 0;
}
#endif

/* Waits for the parker's permit, and for fd if it is >= 0: the fd's flags, plus PK_FLAG if the
   permit was taken; 0 when timeout_ns ran out; -errno. */
static int64_t pk_wait(int32_t fd, int32_t interest, int64_t h, int64_t timeout_ns) {
  pthread_mutex_t *m;
  pk_ent *e = pk_lock(h, &m);
  if (!e) return -EBADF;
  if (e->permit) {
    e->permit = 0;
    pthread_mutex_unlock(m);
    return PK_FLAG;
  }
  pthread_mutex_unlock(m);
  const ec_block_ops *blk = atomic_load(&ec_block_hook);
  if (blk && blk->wait_ev) {
    int64_t r = blk->wait_ev(fd, interest, h, timeout_ns);
    if (r != EC_NOT_A_TASK) return r;
  }
  if (timeout_ns == 0 && fd < 0) return 0;
#if defined(PK_COND)
  if (fd < 0) return pk_wait_cond(h, timeout_ns);
#endif
  pk_waker *k = pk_thread_waker();
  if (!k) return fail();
  int64_t got = ec_pk_attach(h, (void *)(intptr_t)k->w, pk_wake_fd);
  if (got < 0) return got;
  if (got == 1) return PK_FLAG;
  struct pollfd p[2];
  int np = 0;
  if (fd >= 0) {
    p[np].fd = fd;
    p[np].events = (short)(((interest & 1) ? POLLIN : 0) | ((interest & 2) ? POLLOUT : 0));
    np++;
  }
  p[np].fd = k->r;
  p[np].events = POLLIN;
  np++;
  int64_t end = wait_end(timeout_ns);
  int64_t res = 0;
  for (;;) {
    p[0].revents = p[np - 1].revents = 0;
    int n = poll_ns(p, (nfds_t)np, wait_left(timeout_ns, end));
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) {
      res = fail();
      break;
    }
    if (n == 0) {
      if (timeout_ns > 0 && mono_ns() < end) continue; /* a wait longer than one call's */
      break;
    }
    if (np == 2 && (p[0].revents & POLLNVAL)) {
      res = -EBADF;
      break;
    }
    if (np == 2) res = poll_flags(p[0].revents); /* the parker's side is read from the permit below */
    break;
  }
  int64_t pend = ec_pk_detach(h, 1);
  /* no wake can arrive now: empty the waker */
  {
    uint64_t sink[8];
    while (read(k->r, sink, sizeof sink) > 0) {
    }
  }
  if (res >= 0 && pend) res |= PK_FLAG;
  return res;
}

/* Prints the live tasks to stderr (number, state, what each waits for, how long, its function):
   1 when there is a scheduler to ask, 0 when the program runs on threads. */
EC_FN(int64_t, ec_task_dump, (void)) {
  const ec_block_ops *blk = atomic_load(&ec_block_hook);
  if (!blk || !blk->dump) return 0;
  blk->dump();
  return 1;
}

/* Waits until unparked or timeout_ns passes (< 0 forever, 0 not at all): 1 when unparked (the
   permit is taken), 0 when the time ran out, -errno (-EBADF: not a parker). */
EC_FN(int64_t, ec_parker_park_ns, (int64_t h, int64_t timeout_ns)) {
  int64_t r = pk_wait(-1, 0, h, timeout_ns);
  if (r < 0) return r;
  return (r & PK_FLAG) ? 1 : 0;
}

EC_FN(int64_t, ec_parker_park, (int64_t h, int64_t timeout_ms)) { return ec_parker_park_ns(h, ms_to_ns(timeout_ms)); }

/* ec_fd_wait that also ends when the parker is unparked: the flags as ec_fd_wait plus 256 if
   the permit was taken. How a wait on a descriptor is cancelled (std/task Token.wait_fd). */
EC_FN(int64_t, ec_fd_wait_ev_ns, (int32_t fd, int32_t interest, int64_t h, int64_t timeout_ns)) {
  if ((interest & 3) == 0 || (interest & ~3) != 0 || fd < 0) return -EINVAL;
  return pk_wait(fd, interest, h, timeout_ns);
}

EC_FN(int64_t, ec_fd_wait_ev, (int32_t fd, int32_t interest, int64_t h, int64_t timeout_ms)) {
  return ec_fd_wait_ev_ns(fd, interest, h, ms_to_ns(timeout_ms));
}

/* One descriptor's readiness: poll(2) on fd for interest (1 readable, 2 writable), waiting at
   most timeout_ns (< 0 forever, 0 not at all). The flags that are set (1 readable,
   2 writable, 4 error, 8 hang-up), or 0 when the time ran out. A signal doesn't end the
   wait: it is resumed with the time that is left. */
EC_FN(int64_t, ec_fd_wait_ns, (int32_t fd, int32_t interest, int64_t timeout_ns)) {
  if ((interest & 3) == 0 || (interest & ~3) != 0) return -EINVAL;
  const ec_block_ops *blk = atomic_load(&ec_block_hook);
  if (blk) {
    int64_t r = blk->fd_wait(fd, interest, timeout_ns);
    if (r != EC_NOT_A_TASK) return r;
  }
  struct pollfd p;
  p.fd = fd;
  p.events = (short)(((interest & 1) ? POLLIN : 0) | ((interest & 2) ? POLLOUT : 0));
  int64_t end = wait_end(timeout_ns);
  for (;;) {
    p.revents = 0;
    int n = poll_ns(&p, 1, wait_left(timeout_ns, end));
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) return fail();
    if (n == 0) {
      if (timeout_ns > 0 && mono_ns() < end) continue; /* a wait longer than one call's */
      return 0;
    }
    if (p.revents & POLLNVAL) return -EBADF;
    int64_t f = 0;
    if (p.revents & POLLIN) f |= 1;
    if (p.revents & POLLOUT) f |= 2;
    if (p.revents & POLLERR) f |= 4;
    if (p.revents & POLLHUP) f |= 8;
    return f;
  }
}

EC_FN(int64_t, ec_fd_wait, (int32_t fd, int32_t interest, int64_t timeout_ms)) {
  return ec_fd_wait_ns(fd, interest, ms_to_ns(timeout_ms));
}

/* Two descriptors' readiness at once (poll(2) on both): the flags of `fd` in bits 0-3, those of
   `fd2` in bits 4-7 (the same flags as ec_fd_wait), 0 when the time ran out. How a connection waits
   for its socket and for the server's stop signal without a poller of its own. */
static int64_t poll_flags(short revents) {
  int64_t f = 0;
  if (revents & POLLIN) f |= 1;
  if (revents & POLLOUT) f |= 2;
  if (revents & POLLERR) f |= 4;
  if (revents & POLLHUP) f |= 8;
  return f;
}

EC_FN(int64_t, ec_fd_wait2_ns, (int32_t fd, int32_t interest, int32_t fd2, int32_t interest2, int64_t timeout_ns)) {
  if ((interest & 3) == 0 || (interest & ~3) != 0 || (interest2 & 3) == 0 || (interest2 & ~3) != 0) return -EINVAL;
  const ec_block_ops *blk = atomic_load(&ec_block_hook);
  if (blk) {
    int64_t r = blk->fd_wait2(fd, interest, fd2, interest2, timeout_ns);
    if (r != EC_NOT_A_TASK) return r;
  }
  struct pollfd p[2];
  p[0].fd = fd;
  p[0].events = (short)(((interest & 1) ? POLLIN : 0) | ((interest & 2) ? POLLOUT : 0));
  p[1].fd = fd2;
  p[1].events = (short)(((interest2 & 1) ? POLLIN : 0) | ((interest2 & 2) ? POLLOUT : 0));
  int64_t end = wait_end(timeout_ns);
  for (;;) {
    p[0].revents = p[1].revents = 0;
    int n = poll_ns(p, 2, wait_left(timeout_ns, end));
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) return fail();
    if (n == 0) {
      if (timeout_ns > 0 && mono_ns() < end) continue; /* a wait longer than one call's */
      return 0;
    }
    if ((p[0].revents | p[1].revents) & POLLNVAL) return -EBADF;
    return poll_flags(p[0].revents) | (poll_flags(p[1].revents) << 4);
  }
}

EC_FN(int64_t, ec_fd_wait2, (int32_t fd, int32_t interest, int32_t fd2, int32_t interest2, int64_t timeout_ms)) {
  return ec_fd_wait2_ns(fd, interest, fd2, interest2, ms_to_ns(timeout_ms));
}

// ---- io_uring (ABI.md "Async file I/O")

#if defined(__linux__)
/* One ring for the process, made by the first file operation of a task. Raw system calls and
   our own copies of the kernel's structures: no liburing, and no kernel header newer than the
   C library's.

   An operation is a heap record (ur_op) whose address is the request's user_data. Its task
   submits it under UR.mu and, unless the kernel finished it during the submission, parks on a
   Parker of its own; the reaper thread waits in io_uring_enter for completions and unparks.
   The record, and every buffer the request names, is freed by the task after it has seen
   `done`, which is only set from the request's completion: nothing the kernel was given goes
   away before the kernel is done with it. A wait has no deadline and nothing cancels it, so
   there is no other way out. */
int64_t ec_sleep_ns(int64_t ns) EC_SYM(ec_sleep_ns);

#if !defined(SYS_io_uring_setup) && !defined(__alpha__)
#define SYS_io_uring_setup 425
#define SYS_io_uring_enter 426
#define SYS_io_uring_register 427
#endif

struct ur_sqe {
  uint8_t opcode, flags;
  uint16_t ioprio;
  int32_t fd;
  uint64_t off, addr;
  uint32_t len, op_flags;
  uint64_t user_data;
  uint16_t buf_index, personality;
  int32_t splice_fd_in;
  uint64_t pad[2];
};
struct ur_cqe {
  uint64_t user_data;
  int32_t res;
  uint32_t flags;
};
struct ur_params {
  uint32_t sq_entries, cq_entries, flags, sq_thread_cpu, sq_thread_idle, features, wq_fd, resv[3];
  struct {
    uint32_t head, tail, ring_mask, ring_entries, flags, dropped, array, resv1;
    uint64_t user_addr;
  } sq;
  struct {
    uint32_t head, tail, ring_mask, ring_entries, overflow, cqes, flags, resv1;
    uint64_t user_addr;
  } cq;
};
struct ur_probe {
  uint8_t last_op, ops_len;
  uint16_t resv;
  uint32_t resv2[3];
  struct {
    uint8_t op, resv;
    uint16_t flags;
    uint32_t resv2;
  } ops[64];
};
_Static_assert(sizeof(struct ur_sqe) == 64 && sizeof(struct ur_cqe) == 16 && sizeof(struct ur_params) == 120, "io_uring layouts");

typedef struct {
  int64_t parker;  /* what the task parks on; 0 until it has to (under UR.mu) */
  int32_t res;     /* the completion's result */
  int waiting;     /* counted in UR.pending (under UR.mu) */
  atomic_int done; /* set by whoever reads the completion; the task frees the record after */
} ur_op;

enum { UR_NEW = 0, UR_ON = 1, UR_UNAVAILABLE = 2, UR_OFF = 3 };
#define UR_ENTRIES 256

static struct {
  pthread_mutex_t mu;  /* the submission queue, the completion queue's head, the counts */
  pthread_cond_t cv;   /* the reaper sleeps here while nobody is parked */
  atomic_int state;
  int err;             /* why the ring is unavailable (errno) */
  int fd;
  void *sq_map, *cq_map;
  size_t sq_len, cq_len;
  uint32_t *sq_head, *sq_tail, *sq_array, sq_mask;
  uint32_t *cq_head, *cq_tail, cq_mask;
  struct ur_sqe *sqes;
  struct ur_cqe *cqes;
  uint32_t inflight, limit; /* requests the kernel has; never more than the completion queue holds */
  uint32_t pending;         /* of those, the ones whose task is parked */
  atomic_uint_fast64_t count;
} UR = {.mu = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER, .fd = -1};

/* The completions that are there, with UR.mu held: each one's record gets its result, and its
   task is unparked if it parked. */
static void ur_reap(void) {
  uint32_t head = *UR.cq_head, tail = __atomic_load_n(UR.cq_tail, __ATOMIC_ACQUIRE);
  while (head != tail) {
    const struct ur_cqe *c = &UR.cqes[head & UR.cq_mask];
    ur_op *op = (ur_op *)(uintptr_t)c->user_data;
    head++;
    op->res = c->res;
    int64_t pk = op->parker;
    if (op->waiting) UR.pending--;
    UR.inflight--;
    atomic_fetch_add_explicit(&UR.count, 1, memory_order_relaxed);
    atomic_store(&op->done, 1); /* the record is its task's from here on: not touched again */
    if (pk > 0) ec_parker_unpark(pk); /* a handle its task has closed meanwhile is refused */
  }
  __atomic_store_n(UR.cq_head, head, __ATOMIC_RELEASE);
}

/* The reaper: while some task is parked on an operation it waits in the kernel for a completion
   and hands it out. It takes no signals. */
static void *ur_reaper(void *arg) {
  (void)arg;
  for (;;) {
    pthread_mutex_lock(&UR.mu);
    while (UR.pending == 0) pthread_cond_wait(&UR.cv, &UR.mu);
    int fd = UR.fd;
    pthread_mutex_unlock(&UR.mu);
    long n = syscall(SYS_io_uring_enter, fd, 0, 1, 1 /* IORING_ENTER_GETEVENTS */, NULL, (size_t)0);
    if (n < 0 && errno != EINTR && errno != EAGAIN && errno != EBUSY) {
      struct timespec ts = {0, 1000000}; /* the ring's descriptor is gone (the program closed it): look now and then */
      nanosleep(&ts, NULL);
    }
    pthread_mutex_lock(&UR.mu);
    ur_reap();
    pthread_mutex_unlock(&UR.mu);
  }
  return NULL;
}

static void ur_unmap(void) {
  if (UR.sqes) munmap(UR.sqes, (size_t)UR_ENTRIES * sizeof(struct ur_sqe));
  if (UR.cq_map && UR.cq_map != UR.sq_map) munmap(UR.cq_map, UR.cq_len);
  if (UR.sq_map) munmap(UR.sq_map, UR.sq_len);
  if (UR.fd >= 0) close(UR.fd);
  UR.sqes = NULL;
  UR.sq_map = UR.cq_map = NULL;
  UR.fd = -1;
}

/* After fork the ring is the parent's, and so are the reaper and the tasks: the child lets go
   of it and would make its own. */
static void ur_atfork_child(void) {
  pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
  pthread_cond_t c = PTHREAD_COND_INITIALIZER;
  UR.mu = m;
  UR.cv = c;
  if (atomic_load(&UR.state) == UR_ON) {
    ur_unmap();
    UR.inflight = UR.pending = 0;
    atomic_store(&UR.count, 0);
    atomic_store(&UR.state, UR_NEW);
  }
}

/* Makes the ring, with UR.mu held: UR_ON, or why not in UR.err. EIDER_IO_URING=off (or 0)
   turns it off; a kernel without io_uring (ENOSYS), one that forbids it (EPERM: a seccomp
   filter, a container, kernel.io_uring_disabled) or one too old for the operations used here
   (before 5.6) leaves the system calls. */
static int ur_start(void) {
  static int atfork_set;
  const char *e = getenv("EIDER_IO_URING");
  if (e && (strcmp(e, "off") == 0 || strcmp(e, "0") == 0)) return UR_OFF;
  struct ur_params p;
  memset(&p, 0, sizeof p);
  UR.fd = (int)syscall(SYS_io_uring_setup, UR_ENTRIES, &p); /* close-on-exec by itself */
  if (UR.fd < 0) {
    UR.err = errno;
    return UR_UNAVAILABLE;
  }
  UR.err = ENOSYS;
  /* the features and operations of Linux 5.6: completions are never dropped (2), and the probe
     says that read, write and fsync are there */
  struct ur_probe pr;
  memset(&pr, 0, sizeof pr);
  if (!(p.features & 2) || syscall(SYS_io_uring_register, UR.fd, 8 /* IORING_REGISTER_PROBE */, &pr, 64) != 0) goto no;
  static const uint8_t need[] = {UR_FSYNC, UR_READ, UR_WRITE};
  for (size_t i = 0; i < sizeof need; i++)
    if (need[i] > pr.last_op || !(pr.ops[need[i]].flags & 1)) goto no;
  UR.sq_len = p.sq.array + p.sq_entries * sizeof(uint32_t);
  UR.cq_len = p.cq.cqes + p.cq_entries * sizeof(struct ur_cqe);
  if (p.features & 1) { /* IORING_FEAT_SINGLE_MMAP: both rings in one mapping */
    if (UR.cq_len > UR.sq_len) UR.sq_len = UR.cq_len;
    UR.cq_len = UR.sq_len;
  }
  UR.sq_map = mmap(NULL, UR.sq_len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, UR.fd, 0);
  if (UR.sq_map == MAP_FAILED) {
    UR.sq_map = NULL;
    UR.err = errno;
    goto no;
  }
  UR.cq_map = (p.features & 1) ? UR.sq_map : mmap(NULL, UR.cq_len, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, UR.fd, 0x8000000);
  void *sq = mmap(NULL, (size_t)UR_ENTRIES * sizeof(struct ur_sqe), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_POPULATE, UR.fd, 0x10000000);
  if (UR.cq_map == MAP_FAILED || sq == MAP_FAILED || p.sq_entries != UR_ENTRIES) {
    UR.err = errno ? errno : ENOMEM;
    if (UR.cq_map == MAP_FAILED) UR.cq_map = NULL;
    if (sq != MAP_FAILED) munmap(sq, (size_t)UR_ENTRIES * sizeof(struct ur_sqe));
    goto no;
  }
  UR.sqes = sq;
  unsigned char *s = UR.sq_map, *c = UR.cq_map;
  UR.sq_head = (uint32_t *)(void *)(s + p.sq.head);
  UR.sq_tail = (uint32_t *)(void *)(s + p.sq.tail);
  UR.sq_array = (uint32_t *)(void *)(s + p.sq.array);
  UR.sq_mask = *(uint32_t *)(void *)(s + p.sq.ring_mask);
  UR.cq_head = (uint32_t *)(void *)(c + p.cq.head);
  UR.cq_tail = (uint32_t *)(void *)(c + p.cq.tail);
  UR.cq_mask = *(uint32_t *)(void *)(c + p.cq.ring_mask);
  UR.cqes = (struct ur_cqe *)(void *)(c + p.cq.cqes);
  UR.limit = p.cq_entries; /* every request in flight has a place for its completion */
  UR.inflight = UR.pending = 0;
  {
    pthread_t th;
    pthread_attr_t at;
    sigset_t old;
    pthread_attr_init(&at);
    pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
    block_signals(&old);
    int pe = pthread_create(&th, &at, ur_reaper, NULL);
    restore_signals(&old);
    pthread_attr_destroy(&at);
    if (pe != 0) {
      UR.err = pe;
      goto no;
    }
  }
  if (!atfork_set) {
    atfork_set = 1;
    pthread_atfork(NULL, NULL, ur_atfork_child);
  }
  return UR_ON;
no:
  ur_unmap();
  return UR_UNAVAILABLE;
}

static int ur_state(void) {
  int st = atomic_load(&UR.state);
  if (st != UR_NEW) return st;
  pthread_mutex_lock(&UR.mu);
  st = atomic_load(&UR.state);
  if (st == UR_NEW) {
    st = ur_start();
    atomic_store(&UR.state, st);
  }
  pthread_mutex_unlock(&UR.mu);
  return st;
}

/* Whether the caller is a task whose file operations go through the ring. */
static int ur_on(void) {
  const ec_block_ops *blk = atomic_load(&ec_block_hook);
  if (!blk || !blk->in_task || !blk->in_task()) return 0;
  return ur_state() == UR_ON;
}

/* One operation through the ring (only after ur_on): the calling task parks until the kernel
   has finished it. The system call's result, or UR_NONE: the ring did not take it (it has as
   many requests as it has room for completions, or the kernel refused the submission), or the
   kernel gave it back without doing it (-EAGAIN: a descriptor that does not wait; -ECANCELED). */
EC_NOINLINE static int64_t ur_run(int opcode, int fd, uint64_t off, const void *addr, uint32_t len, uint32_t op_flags) {
  for (;;) {
    ur_op *op = calloc(1, sizeof *op);
    if (!op) return UR_NONE;
    pthread_mutex_lock(&UR.mu);
    if (atomic_load(&UR.state) != UR_ON || UR.inflight >= UR.limit) {
      pthread_mutex_unlock(&UR.mu);
      free(op);
      return UR_NONE;
    }
    uint32_t tail = *UR.sq_tail, at = tail & UR.sq_mask;
    struct ur_sqe *q = &UR.sqes[at];
    memset(q, 0, sizeof *q);
    q->opcode = (uint8_t)opcode;
    q->fd = fd;
    q->off = off;
    q->addr = (uint64_t)(uintptr_t)addr;
    q->len = len;
    q->op_flags = op_flags;
    q->user_data = (uint64_t)(uintptr_t)op;
    UR.sq_array[at] = at;
    __atomic_store_n(UR.sq_tail, tail + 1, __ATOMIC_RELEASE);
    long n = syscall(SYS_io_uring_enter, UR.fd, 1, 0, 0, NULL, (size_t)0);
    /* whatever the call answered, the queue's head says whether the kernel took the request */
    if (n != 1 && __atomic_load_n(UR.sq_head, __ATOMIC_ACQUIRE) != tail + 1) {
      __atomic_store_n(UR.sq_tail, tail, __ATOMIC_RELEASE); /* it did not: take the entry back */
      pthread_mutex_unlock(&UR.mu);
      free(op);
      return UR_NONE;
    }
    UR.inflight++;
    ur_reap(); /* data that was in memory is there already: no park, and the reaper is not needed */
    int64_t pk = 0;
    if (!atomic_load(&op->done)) {
      pk = ec_parker_new();
      if (pk > 0) {
        op->parker = pk;
        op->waiting = 1;
        UR.pending++;
        pthread_cond_signal(&UR.cv);
      }
    }
    pthread_mutex_unlock(&UR.mu);
    while (!atomic_load(&op->done)) {
      if (pk > 0 && pk_wait(-1, 0, pk, -1) >= 0) continue;
      /* no parker to be had: look for the completion now and then */
      ec_sleep_ns(200000);
      pthread_mutex_lock(&UR.mu);
      ur_reap();
      pthread_mutex_unlock(&UR.mu);
    }
    if (pk > 0) ec_parker_close(pk);
    int64_t res = op->res;
    free(op);
    if (res == -EINTR) continue; /* as the system call is retried */
    if (res == -EAGAIN || res == -ECANCELED) return UR_NONE;
    return res;
  }
}
#endif

/* q 0: whether file operations of tasks go through io_uring: 1 (the ring is made now if it was
   not), 0 with EIDER_IO_URING=off, -errno when the system has no io_uring or forbids it
   (io_uring_setup's error; -ENOSYS on a system that is not Linux). q 1: how many operations the
   ring has completed. */
EC_FN(int64_t, ec_io_uring, (int32_t q)) {
#if defined(__linux__)
  if (q == 1) return (int64_t)atomic_load(&UR.count);
  if (q != 0) return -EINVAL;
  int st = ur_state();
  return st == UR_ON ? 1 : st == UR_OFF ? 0 : -(int64_t)(UR.err ? UR.err : ENOSYS);
#else
  return q == 0 ? -ENOSYS : q == 1 ? 0 : -EINVAL;
#endif
}

// ---- time (ABI.md "Time")

/* Nanoseconds on a clock that never goes backwards or jumps (not counting suspend), from an
   arbitrary start. */
EC_FN(int64_t, ec_time_mono_ns, (void)) {
  struct timespec t;
#if defined(__APPLE__) && defined(CLOCK_UPTIME_RAW)
  if (clock_gettime(CLOCK_UPTIME_RAW, &t) != 0) return fail();
#else
  if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) return fail();
#endif
  return (int64_t)t.tv_sec * 1000000000 + (int64_t)t.tv_nsec;
}

/* Nanoseconds since 1970-01-01 UTC (CLOCK_REALTIME; it can jump). */
EC_FN(int64_t, ec_time_wall_ns, (void)) {
  struct timespec t;
  if (clock_gettime(CLOCK_REALTIME, &t) != 0) return fail();
  return (int64_t)t.tv_sec * 1000000000 + (int64_t)t.tv_nsec;
}

/* Sleep at least ns nanoseconds; a signal doesn't cut it short. */
EC_FN(int64_t, ec_sleep_ns, (int64_t ns)) {
  const ec_block_ops *blk = atomic_load(&ec_block_hook);
  if (blk) {
    int64_t r = blk->sleep_ns(ns);
    if (r != EC_NOT_A_TASK) return r;
  }
  if (ns <= 0) return 0;
  struct timespec t = {(time_t)(ns / 1000000000), (long)(ns % 1000000000)}, rem;
  while (nanosleep(&t, &rem) != 0) {
    if (errno != EINTR) return fail();
    t = rem;
  }
  return 0;
}

// ---- signals (ABI.md "Signals")

static int64_t make_sig_pipe(void) {
  int p[2];
  if (cloexec_pipe(p) != 0) return fail();
  if (set_cloexec_nonblock(p[0], 1) != 0 || set_cloexec_nonblock(p[1], 1) != 0) {
    int64_t e = fail();
    close(p[0]);
    close(p[1]);
    return e;
  }
  sig_pipe[1] = p[1];
  sig_pipe[0] = p[0];
  return p[0];
}

/* The read end of the process's signal pipe (created on first use; the same descriptor every
   time; never close it). Each delivery of a signal set to 2 by ec_signal_set is one byte,
   its Eider number. Non-blocking. A failure is not kept: the next call tries again. */
EC_FN(int64_t, ec_signal_fd, (void)) {
  pthread_mutex_lock(&sig_pipe_mu);
  int64_t r = sig_pipe[0] >= 0 ? sig_pipe[0] : make_sig_pipe();
  pthread_mutex_unlock(&sig_pipe_mu);
  return r;
}

/* how: 0 default action, 1 ignore, 2 deliver to the signal pipe (SA_RESTART). */
EC_FN(int64_t, ec_signal_set, (int32_t sig, int32_t how)) {
  int n = sig_native(sig);
  if (n <= 0 || how < 0 || how > 2) return -EINVAL;
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sigemptyset(&sa.sa_mask);
  if (how == 2) {
    int64_t p = ec_signal_fd();
    if (p < 0) return p;
    sa.sa_handler = on_signal;
    sa.sa_flags = SA_RESTART | (n == SIGCHLD ? SA_NOCLDSTOP : 0);
  } else {
    sa.sa_handler = how == 0 ? SIG_DFL : SIG_IGN;
  }
  return sigaction(n, &sa, NULL) == 0 ? 0 : fail();
}

/* Block (block != 0) or unblock sig in the calling thread's mask. */
EC_FN(int64_t, ec_signal_mask, (int32_t sig, int32_t block)) {
  int n = sig_native(sig);
  if (n <= 0) return -EINVAL;
  sigset_t s;
  sigemptyset(&s);
  sigaddset(&s, n);
  int e = pthread_sigmask(block ? SIG_BLOCK : SIG_UNBLOCK, &s, NULL);
  return e ? -(int64_t)e : 0;
}

// ---- randomness (ABI.md "Randomness")

/* n bytes (at most EC_READ_MAX) from the OS's CSPRNG into out. Linux: getrandom, which
   waits until the kernel pool is first seeded, or with nonblock != 0 returns -EAGAIN then.
   macOS and the BSDs: arc4random_buf (never fails, never blocks). */
EC_FN(int64_t, ec_random, (int64_t n, int32_t nonblock)) {
  out_len = 0;
  if (n < 0 || n > EC_READ_MAX) return -EINVAL;
  reserve(&out_p, &out_cap, (size_t)n + 1);
#if defined(__linux__)
  size_t got = 0;
  while (got < (size_t)n) {
    ssize_t r = getrandom(out_p + got, (size_t)n - got, nonblock ? GRND_NONBLOCK : 0);
    if (r < 0) {
      if (errno == EINTR) continue;
      return fail();
    }
    got += (size_t)r;
  }
#elif defined(__APPLE__) || defined(EC_BSD)
  (void)nonblock;
  arc4random_buf(out_p, (size_t)n);
#else
  (void)nonblock;
  return -ENOSYS; /* never a time-based fallback */
#endif
  out_len = (size_t)n;
  out_p[out_len] = 0;
  return n;
}

/* n bytes (at most 256) of OS randomness straight into dst, for the language runtime's Map
   seeds (core/RUNTIME.md "Map hashing"): as ec_random, but through no buffer, so it can run in
   the middle of a sequence of core calls. 0, or -errno; blocks until the kernel pool is seeded.
   There is no fallback. */
int64_t ec_random_fill(void *dst, uint64_t n);
int64_t ec_random_fill(void *dst, uint64_t n) {
  if (n > 256) return -EINVAL;
#if defined(__linux__)
  size_t got = 0;
  while (got < (size_t)n) {
    ssize_t r = getrandom((unsigned char *)dst + got, (size_t)n - got, 0);
    if (r < 0) {
      if (errno == EINTR) continue;
      return -(int64_t)errno;
    }
    got += (size_t)r;
  }
  return 0;
#elif defined(__APPLE__) || defined(EC_BSD)
  arc4random_buf(dst, (size_t)n);
  return 0;
#else
  return -ENOSYS;
#endif
}

// ---- processes (ABI.md "Processes")

#if defined(__APPLE__)
#define EC_ENVIRON (*_NSGetEnviron())
#else
extern char **environ;
#define EC_ENVIRON environ
#endif

// ---- namespaces, TUN/TAP, netlink (ABI.md "Namespaces", "TUN/TAP", "Netlink"); Linux only

/* Namespace kinds (Eider's numbers, a bit each): 1 user, 2 network, 4 mount, 8 pid, 16 UTS,
   32 IPC, 64 cgroup. */
#define EC_NS_ALL 127
#if defined(__linux__)
#include <net/if.h>
#include <sys/ioctl.h>
/* The kernel's headers when the C library's directory has them; a musl sysroot often has not, so the
   few numbers and the one record used here are also written out: they are kernel ABI and the same on
   every architecture Eider builds for (EI_NO_LINUX_HEADERS forces this branch, for the test). */
#if !defined(EI_NO_LINUX_HEADERS) && defined(__has_include) && __has_include(<linux/if_tun.h>) && __has_include(<linux/netlink.h>)
#include <linux/if_tun.h>
#include <linux/netlink.h>
#else
#if !defined(IFF_TUN)
#define IFF_TUN 0x0001
#define IFF_TAP 0x0002
#endif
#define IFF_MULTI_QUEUE 0x0100
#define IFF_NO_PI 0x1000
#define IFF_VNET_HDR 0x4000
#define TUNSETIFF _IOW('T', 202, int)
#define TUNSETPERSIST _IOW('T', 203, int)
#define NETLINK_EXT_ACK 11
struct sockaddr_nl {
  sa_family_t nl_family;
  unsigned short nl_pad;
  uint32_t nl_pid;
  uint32_t nl_groups;
};
#endif
#if !defined(CLONE_NEWCGROUP)
#define CLONE_NEWCGROUP 0x02000000 /* Linux 4.6; the number is the kernel's on every architecture */
#endif
#if !defined(SOL_NETLINK)
#define SOL_NETLINK 270
#endif
#if !defined(NETLINK_EXT_ACK)
#define NETLINK_EXT_ACK 11 /* Linux 4.12 */
#endif
#define EC_LINUX_SETUP 1

static int ns_clone_flags(int32_t kinds) {
  int f = 0;
  if (kinds & 1) f |= CLONE_NEWUSER;
  if (kinds & 2) f |= CLONE_NEWNET;
  if (kinds & 4) f |= CLONE_NEWNS;
  if (kinds & 8) f |= CLONE_NEWPID;
  if (kinds & 16) f |= CLONE_NEWUTS;
  if (kinds & 32) f |= CLONE_NEWIPC;
  if (kinds & 64) f |= CLONE_NEWCGROUP;
  return f;
}

/* One write(2) of `text` to the file at `path` (a /proc id-map file takes its whole content in one
   write). Async-signal-safe: used between fork and exec. 0, or -1 with errno. */
static int write_once(const char *path, const char *text, size_t n) {
  int fd;
  do fd = open(path, O_WRONLY | O_CLOEXEC); while (fd < 0 && errno == EINTR);
  if (fd < 0) return -1;
  ssize_t w;
  do w = write(fd, text, n); while (w < 0 && errno == EINTR);
  int e = errno;
  close(fd);
  if (w < 0) {
    errno = e;
    return -1;
  }
  if ((size_t)w != n) {
    errno = EIO;
    return -1;
  }
  return 0;
}

/* In a process that has just entered a new user namespace: map one user id and one group id
   (`umap`, `gmap`: "<inside> <outside> 1"), after denying setgroups, which an unprivileged
   process must do before it may write gid_map (a kernel before 3.19 has no such file). */
static int ns_map_self(const char *umap, const char *gmap) {
  if (write_once("/proc/self/setgroups", "deny", 4) < 0 && errno != ENOENT) return -1;
  if (write_once("/proc/self/uid_map", umap, strlen(umap)) < 0) return -1;
  return write_once("/proc/self/gid_map", gmap, strlen(gmap));
}
#endif

/* ec_spawn_ex flags, stream modes and failure stages (ABI.md "Processes"). */
#define SPAWN_NEW_SESSION 1
#define SPAWN_NEW_GROUP 2
#define SPAWN_CLEAR_ENV 4
#define SPAWN_CWD 8
#define SPAWN_MODES 0xff
#define SPAWN_MAX_STRINGS 100000000 /* arguments or environment entries: far above any ARG_MAX */
enum { SP_FORK = 0, SP_OPEN = 10 /* + stream 0..2 */, SP_CHDIR = 20, SP_SESSION = 21, SP_STDIO = 22, SP_EXEC = 23, SP_UNSHARE = 24, SP_IDMAP = 25 };

/* The child's environment: ours without the names `ent` sets, then `ent` (NAME=value); or only
   `ent` when `clear`. Built before the fork (it allocates). NULL: out of memory. */
static char **spawn_env(int clear, int n, const char **ent) {
  size_t base = 0;
  if (!clear)
    while (EC_ENVIRON && EC_ENVIRON[base]) base++;
  char **envp = calloc(base + (size_t)n + 1, sizeof *envp);
  if (!envp) return NULL;
  size_t m = 0;
  if (!clear) {
    for (size_t i = 0; i < base; i++) {
      int hidden = 0;
      for (int j = 0; j < n && !hidden; j++) {
        size_t nl = (size_t)(strchr(ent[j], '=') - ent[j]);
        hidden = strncmp(EC_ENVIRON[i], ent[j], nl) == 0 && EC_ENVIRON[i][nl] == '=';
      }
      if (!hidden) envp[m++] = EC_ENVIRON[i];
    }
  }
  for (int j = 0; j < n; j++) envp[m++] = (char *)ent[j];
  return envp;
}

/* The one process start. `*_spec`: stream mode in the low byte (0 inherit, 1 /dev/null, 2 pipe,
   3 file: read for stdin, created and truncated for stdout and stderr, 4 file appended (not stdin),
   5 a descriptor of ours in bits 8.. (a duplicate), 6 stderr only: the same as stdout), `flags`:
   1 new session, 2 new process group, 4 the environment is only the given entries, 8 a working
   directory. `in` = argc argument strings, envc `NAME=value` strings, the directory when flag 8,
   then the path of each stream of mode 3 or 4, in stream order, all NUL-terminated. On failure
   -errno and out = u32 stage (SP_*: which step, 10 + n a stream's file or descriptor), the child
   already reaped; else the pid and out = our ends of the three pipes, as ec_spawn.
   `ns` (ec_spawn_ns; 0 for ec_spawn_ex): the namespace kinds the child leaves ours for before
   anything else (unshare), plus 256: in a new user namespace it is user and group 0 (else it
   keeps its ids); the child writes its own one-id maps. Stages 24 (unshare) and 25 (the maps). */
static int64_t spawn_impl(int32_t in_spec, int32_t out_spec, int32_t err_spec, int32_t flags, int32_t argc, int32_t envc, int32_t ns) {
  int32_t spec[3] = {in_spec, out_spec, err_spec};
  int mode[3], sfd[3];
  out_len = 0;
  if (argc < 1 || envc < 0 || flags < 0 || flags > 15) return -EINVAL;
  if (ns < 0 || ns > (EC_NS_ALL | 256) || ((ns & 256) && !(ns & 1))) return -EINVAL;
#if defined(EC_LINUX_SETUP)
  char umap[48] = "", gmap[48] = "";
  if (ns & 1) { /* made before the fork: snprintf is not for the child */
    unsigned uid = (unsigned)geteuid(), gid = (unsigned)getegid();
    snprintf(umap, sizeof umap, "%u %u 1", (ns & 256) ? 0u : uid, uid);
    snprintf(gmap, sizeof gmap, "%u %u 1", (ns & 256) ? 0u : gid, gid);
  }
#else
  if (ns) return -ENOSYS;
#endif
  if (argc > SPAWN_MAX_STRINGS || envc > SPAWN_MAX_STRINGS) return -EINVAL; /* nstr below cannot overflow */
  int nstr = argc + envc + ((flags & SPAWN_CWD) ? 1 : 0);
  for (int k = 0; k < 3; k++) {
    if (spec[k] < 0) return -EINVAL;
    mode[k] = spec[k] & SPAWN_MODES;
    sfd[k] = spec[k] >> 8;
    int top = k == 0 ? 3 : k == 1 ? 5 : 6;
    if (mode[k] > top || (k == 0 && mode[k] == 4)) return -EINVAL;
    if (mode[k] == 3 || mode[k] == 4) nstr++;
  }
  if (!arg(nstr - 1) || arg(nstr)) return -EINVAL;
  char **argv = calloc((size_t)argc + 1, sizeof *argv);
  const char **ent = calloc((size_t)envc + 1, sizeof *ent);
  if (!argv || !ent) {
    free(argv);
    free(ent);
    return -ENOMEM;
  }
  for (int k = 0; k < argc; k++) argv[k] = (char *)arg(k);
  for (int k = 0; k < envc; k++) {
    ent[k] = arg(argc + k);
    if (ent[k][0] == '=' || !strchr(ent[k], '=')) {
      free(argv);
      free(ent);
      return -EINVAL;
    }
  }
  int next = argc + envc;
  const char *cwd = (flags & SPAWN_CWD) ? arg(next++) : NULL;
  const char *path[3] = {NULL, NULL, NULL};
  for (int k = 0; k < 3; k++)
    if (mode[k] == 3 || mode[k] == 4) path[k] = arg(next++);
  char **envp = (envc > 0 || (flags & SPAWN_CLEAR_ENV)) ? spawn_env(flags & SPAWN_CLEAR_ENV, envc, ent) : NULL;
  free(ent);
  if ((envc > 0 || (flags & SPAWN_CLEAR_ENV)) && !envp) {
    free(argv);
    return -ENOMEM;
  }
  int p[3][2] = {{-1, -1}, {-1, -1}, {-1, -1}}, xp[2] = {-1, -1}, nul = -1, fsrc[3] = {-1, -1, -1};
  int64_t err = 0;
  int stage = SP_FORK;
  if (mode[0] == 2) ignore_sigpipe_once();
  for (int k = 0; k < 3 && !err; k++)
    if (mode[k] == 2 && cloexec_pipe(p[k]) != 0) err = fail();
  if (!err && (mode[0] == 1 || mode[1] == 1 || mode[2] == 1)) {
    nul = open("/dev/null", O_RDWR | O_CLOEXEC);
    if (nul < 0) err = fail();
  }
  for (int k = 0; k < 3 && !err; k++) {
    if (mode[k] == 3 || mode[k] == 4) {
      int of = k == 0 ? O_RDONLY : O_WRONLY | O_CREAT | (mode[k] == 4 ? O_APPEND : O_TRUNC);
      do fsrc[k] = open(path[k], of | O_CLOEXEC, 0666); while (fsrc[k] < 0 && errno == EINTR);
      if (fsrc[k] < 0) {
        err = fail();
        stage = SP_OPEN + k;
      }
    } else if (mode[k] == 5 && fcntl(sfd[k], F_GETFD) < 0) {
      err = fail();
      stage = SP_OPEN + k;
    }
  }
  if (!err && cloexec_pipe(xp) != 0) err = fail();
  pid_t pid = -1;
  if (!err) {
    fflush(stdout);
    fflush(stderr);
    sigset_t oldmask;
    block_signals(&oldmask);
    pid = fork();
    if (pid != 0) restore_signals(&oldmask);
    if (pid < 0) err = fail();
  }
  if (pid == 0) {
    /* only async-signal-safe calls until exec; every source lifted above 0..2 first, so no
       dup2 overwrites one still needed */
    child_reset_signals();
    int x = above_stdio(xp[1]);
    int src[3];
    for (int k = 0; k < 3; k++)
      src[k] = above_stdio(mode[k] == 2 ? p[k][k == 0 ? 0 : 1] : mode[k] == 1 ? nul : (mode[k] == 3 || mode[k] == 4) ? fsrc[k] : mode[k] == 5 ? sfd[k] : -1);
    if (x < 0) { /* no descriptor to spare: report on the pipe itself, so the parent sees a failed start, not a child that exited 127 */
      int e[2] = {SP_STDIO, errno};
      (void)!write(xp[1], e, sizeof e);
      _exit(127);
    }
    int rep[2];
#define SPAWN_FAIL(st) \
  do { \
    rep[0] = (st); \
    rep[1] = errno; \
    (void)!write(x, rep, sizeof rep); \
    _exit(127); \
  } while (0)
#if defined(EC_LINUX_SETUP)
    if (ns) {
      if (unshare(ns_clone_flags(ns)) < 0) SPAWN_FAIL(SP_UNSHARE);
      if ((ns & 1) && ns_map_self(umap, gmap) < 0) SPAWN_FAIL(SP_IDMAP);
    }
#endif
    if ((flags & SPAWN_NEW_SESSION) ? setsid() < 0 : (flags & SPAWN_NEW_GROUP) && setpgid(0, 0) < 0) SPAWN_FAIL(SP_SESSION);
    if (cwd && chdir(cwd) < 0) SPAWN_FAIL(SP_CHDIR);
    for (int k = 0; k < 3; k++) {
      if (mode[k] == 0 || mode[k] == 6) continue;
      if (src[k] < 0 || dup2(src[k], k) < 0) SPAWN_FAIL(SP_STDIO);
    }
    if (mode[2] == 6 && dup2(1, 2) < 0) SPAWN_FAIL(SP_STDIO);
    if (envp) EC_ENVIRON = envp;
    execvp(argv[0], argv);
    SPAWN_FAIL(SP_EXEC);
#undef SPAWN_FAIL
  }
  free(argv);
  free(envp);
  close_fd(&nul);
  close_fd(&xp[1]);
  close_fd(&p[0][0]);
  close_fd(&p[1][1]);
  close_fd(&p[2][1]);
  for (int k = 0; k < 3; k++) close_fd(&fsrc[k]);
  if (!err) {
    int rep[2] = {0, 0};
    ssize_t got;
    do got = read(xp[0], rep, sizeof rep); while (got < 0 && errno == EINTR);
    if (got > 0) { /* the child failed before or at exec and has exited */
      int st;
      while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
      err = got == (ssize_t)sizeof rep && rep[1] > 0 ? -(int64_t)rep[1] : -EIO;
      stage = got == (ssize_t)sizeof rep ? rep[0] : SP_EXEC;
    }
  }
  close_fd(&xp[0]);
  if (err) {
    close_fd(&p[0][1]);
    close_fd(&p[1][0]);
    close_fd(&p[2][0]);
    out_len = 0;
    out_u32((uint32_t)stage);
    return err;
  }
  out_u32((uint32_t)p[0][1]);
  out_u32((uint32_t)p[1][0]);
  out_u32((uint32_t)p[2][0]);
  return pid;
}

EC_FN(int64_t, ec_spawn_ex, (int32_t in_spec, int32_t out_spec, int32_t err_spec, int32_t flags, int32_t argc, int32_t envc)) {
  return spawn_impl(in_spec, out_spec, err_spec, flags, argc, envc, 0);
}

/* ec_spawn_ex with the child in new namespaces (`ns`, above). -ENOSYS where there are none. */
EC_FN(int64_t, ec_spawn_ns, (int32_t in_spec, int32_t out_spec, int32_t err_spec, int32_t flags, int32_t argc, int32_t envc, int32_t ns)) {
  return spawn_impl(in_spec, out_spec, err_spec, flags, argc, envc, ns);
}

/* The calling thread leaves the namespaces of `kinds` for new ones (unshare(2)). */
EC_FN(int64_t, ec_unshare, (int32_t kinds)) {
  if (kinds <= 0 || kinds > EC_NS_ALL) return -EINVAL;
#if defined(EC_LINUX_SETUP)
  return unshare(ns_clone_flags(kinds)) < 0 ? fail() : 0;
#else
  return -ENOSYS;
#endif
}

/* The calling thread joins the namespace `fd` refers to (setns(2)); `kind` 0 for any kind, or the
   one kind it must be. */
EC_FN(int64_t, ec_setns, (int32_t fd, int32_t kind)) {
  if (fd < 0 || kind < 0 || kind > EC_NS_ALL || (kind & (kind - 1))) return -EINVAL;
#if defined(EC_LINUX_SETUP)
  return setns(fd, ns_clone_flags(kind)) < 0 ? fail() : 0;
#else
  return -ENOSYS;
#endif
}

#if defined(EC_LINUX_SETUP)
/* One descriptor made inside another network namespace. setns changes only the calling thread,
   and a task can resume on another thread, so the namespace is never changed on a thread that runs
   Eider code: a thread of its own enters the namespace, makes the descriptor and ends, and the
   caller waits for it. The descriptor belongs to the process; the namespace it was made in stays
   with it. The job is all the thread reads or writes (the buffers are per thread). */
enum { NSJOB_NETLINK, NSJOB_SOCK, NSJOB_TUN };
struct ns_job {
  int op, nsfd;
  int32_t a, b, c;
  char name[IFNAMSIZ];
  int64_t result;
};

static int64_t netlink_open(int32_t protocol) {
  int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, protocol);
  if (fd < 0) return fail();
  struct sockaddr_nl a;
  memset(&a, 0, sizeof a);
  a.nl_family = AF_NETLINK;
  if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) {
    int64_t r = fail();
    close(fd);
    return r;
  }
  int one = 1; /* the kernel's reason for an error, as text, where it gives one; older kernels refuse the option */
  (void)setsockopt(fd, SOL_NETLINK, NETLINK_EXT_ACK, &one, sizeof one);
  return fd;
}

/* flags: 1 tap (else tun), 2 no packet information header, 4 multi-queue, 8 persistent,
   16 non-blocking, 32 virtio-net header. `name` in (may be empty or a "tap%d" pattern), the
   interface's name out. */
static int64_t tun_open(int32_t flags, char name[IFNAMSIZ]) {
  int fd;
  do fd = open("/dev/net/tun", O_RDWR | O_CLOEXEC | ((flags & 16) ? O_NONBLOCK : 0)); while (fd < 0 && errno == EINTR);
  if (fd < 0) return fail();
  struct ifreq r;
  memset(&r, 0, sizeof r);
  memcpy(r.ifr_name, name, IFNAMSIZ - 1);
  int f = (flags & 1) ? IFF_TAP : IFF_TUN;
  if (flags & 2) f |= IFF_NO_PI;
  if (flags & 4) f |= IFF_MULTI_QUEUE;
  if (flags & 32) f |= IFF_VNET_HDR;
  r.ifr_flags = (short)f;
  if (ioctl(fd, TUNSETIFF, &r) < 0 || ((flags & 8) && ioctl(fd, TUNSETPERSIST, (unsigned long)1) < 0)) {
    int64_t e = fail();
    close(fd);
    return e;
  }
  memcpy(name, r.ifr_name, IFNAMSIZ);
  name[IFNAMSIZ - 1] = 0;
  return fd;
}

static int64_t ns_job_do(struct ns_job *j) {
  if (j->op == NSJOB_NETLINK) return netlink_open(j->a);
  if (j->op == NSJOB_SOCK) return ec_sock_open(j->a, j->b, j->c);
  return tun_open(j->a, j->name);
}

static void *ns_job_thread(void *p) {
  struct ns_job *j = p;
  j->result = setns(j->nsfd, CLONE_NEWNET) < 0 ? fail() : ns_job_do(j);
  return NULL;
}

/* Run the job here (nsfd < 0), or in network namespace `nsfd` on a thread of its own. */
static int64_t ns_job_run(struct ns_job *j) {
  if (j->nsfd < 0) return ns_job_do(j);
  pthread_t th;
  sigset_t old;
  block_signals(&old); /* the thread takes none of the process's signals */
  int e = pthread_create(&th, NULL, ns_job_thread, j);
  restore_signals(&old);
  if (e != 0) return -(int64_t)e;
  pthread_join(th, NULL);
  return j->result;
}
#endif

/* A netlink socket of `protocol` (0 is rtnetlink), bound, with the kernel as its peer; made in
   network namespace `nsfd` when that is >= 0. Written with ec_sock_send, read with ec_sock_recv. */
EC_FN(int64_t, ec_netlink_open, (int32_t protocol, int32_t nsfd)) {
  if (protocol < 0 || protocol > 31) return -EINVAL;
#if defined(EC_LINUX_SETUP)
  struct ns_job j = {NSJOB_NETLINK, nsfd, protocol, 0, 0, "", 0};
  return ns_job_run(&j);
#else
  (void)nsfd;
  return -ENOSYS;
#endif
}

/* The three calls a netlink conversation needs after ec_netlink_open, under their own names so that
   core/osadmin.ei can bind them (an Eider module can't bind a C function another module binds). */
EC_FN(int64_t, ec_netlink_send, (int32_t fd)) { return ec_sock_send(fd); }
EC_FN(int64_t, ec_netlink_recv, (int32_t fd, int64_t max)) { return ec_sock_recv(fd, max, 0); }
EC_FN(int64_t, ec_netlink_close, (int32_t fd)) { return ec_fd_close(fd); }

/* ec_sock_open in network namespace `nsfd`. */
EC_FN(int64_t, ec_sock_open_in, (int32_t nsfd, int32_t family, int32_t type, int32_t nonblock)) {
  if (nsfd < 0) return -EBADF;
#if defined(EC_LINUX_SETUP)
  struct ns_job j = {NSJOB_SOCK, nsfd, family, type, nonblock, "", 0};
  return ns_job_run(&j);
#else
  (void)family;
  (void)type;
  (void)nonblock;
  return -ENOSYS;
#endif
}

/* Open /dev/net/tun and attach to (or create) the interface named in[0] (tun_open's flags), in
   network namespace `nsfd` when that is >= 0. The descriptor; out = the interface's name. */
EC_FN(int64_t, ec_tun_open, (int32_t flags, int32_t nsfd)) {
  out_len = 0;
  if (flags < 0 || flags > 63) return -EINVAL;
#if defined(EC_LINUX_SETUP)
  const char *n = arg(0);
  size_t len = n ? strlen(n) : 0;
  if (len != in_len || len >= IFNAMSIZ) return -EINVAL; /* one name, no NUL inside, short enough */
  struct ns_job j = {NSJOB_TUN, nsfd, flags, 0, 0, "", 0};
  if (len) memcpy(j.name, n, len);
  int64_t r = ns_job_run(&j);
  if (r >= 0) out_put(j.name, strlen(j.name));
  return r;
#else
  (void)nsfd;
  return -ENOSYS;
#endif
}

/* Whether the interface of tun descriptor `fd` stays when its last descriptor closes. */
EC_FN(int64_t, ec_tun_persist, (int32_t fd, int32_t on)) {
#if defined(EC_LINUX_SETUP)
  return ioctl(fd, TUNSETPERSIST, (unsigned long)(on ? 1 : 0)) < 0 ? fail() : 0;
#else
  (void)fd;
  (void)on;
  return -ENOSYS;
#endif
}

/* Start in = argv (searched on PATH). in_mode/out_mode/err_mode for the child's 0/1/2:
   0 inherit, 1 /dev/null, 2 a pipe. Returns the pid; out = our ends of the three pipes (4
   bytes LE each, -1 where not a pipe), close-on-exec and blocking. ec_spawn_ex with no options. */
EC_FN(int64_t, ec_spawn, (int32_t in_mode, int32_t out_mode, int32_t err_mode)) {
  out_len = 0;
  if (in_len == 0) return -EINVAL;
  int32_t mode[3] = {in_mode, out_mode, err_mode};
  for (int k = 0; k < 3; k++)
    if (mode[k] < 0 || mode[k] > 2) return -EINVAL;
  int argc = 0;
  while (arg(argc)) argc++;
  int64_t r = ec_spawn_ex(in_mode, out_mode, err_mode, 0, argc, 0);
  if (r < 0) out_len = 0;
  return r;
}

static uint32_t le32_at(const unsigned char *b) {
  return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

/* The one run: the child is started by ec_spawn_ex (so it has the same options: environment,
   directory, session), its stdout/stderr are collected, `sdata` is fed to its stdin when `has_in`
   (then closed), and it is reaped; contract in ABI.md "Running a program". `in` holds the strings
   ec_spawn_ex takes (NUL-separated). */
static int64_t run_impl(int out_mode, int err_mode, int64_t timeout_ms, int flags, int argc, int envc, int has_in, const unsigned char *sdata, size_t slen) {
  int limited = timeout_ms > 0;
  if (timeout_ms > 1000000000000) timeout_ms = 1000000000000; /* ~31 years: no overflow */
  int64_t deadline = limited ? now_ms() + timeout_ms : 0;
  /* a deadline puts the child in its own group, so it reaches `sh -c` pipelines and other
     grandchildren; without one the child stays in ours (terminal job control works as usual) */
  int64_t sp = ec_spawn_ex(has_in ? 2 : 0, out_mode ? 2 : 0, err_mode ? 2 : 0, (flags & (SPAWN_NEW_SESSION | SPAWN_CLEAR_ENV | SPAWN_CWD)) | (limited ? SPAWN_NEW_GROUP : 0), argc, envc);
  if (sp < 0) return sp; /* out = the failed step (ec_spawn_ex) */
  pid_t pid = (pid_t)sp;
  int ip = -1, op = -1, ep = -1;
  if (out_len >= 12) {
    ip = (int)le32_at(out_p);
    op = (int)le32_at(out_p + 4);
    ep = (int)le32_at(out_p + 8);
  }
  if (limited) setpgid(pid, pid); /* also here, so the group exists whichever runs first */
  size_t soff = 0;
  if (ip >= 0) {
    int fl = fcntl(ip, F_GETFL);
    if (fl >= 0) fcntl(ip, F_SETFL, fl | O_NONBLOCK);
    if (slen == 0) close_fd(&ip); /* nothing to feed: the child sees end of input at once */
  }
  int status = 0, reaped = 0, stage = 0; /* stage: 0 running, 1 TERM sent, 2 KILL sent */
  int64_t err = 0;
  out_len = 0;
  out_put("\0\0\0\0\0\0\0\0", 8);
  unsigned char *eb = NULL;
  size_t elen = 0, ecap = 0;
  char buf[65536];
  for (;;) {
    struct pollfd pf[3];
    nfds_t n = 0;
    if (op >= 0) { pf[n].fd = op; pf[n].events = POLLIN; pf[n].revents = 0; n++; }
    if (ep >= 0) { pf[n].fd = ep; pf[n].events = POLLIN; pf[n].revents = 0; n++; }
    if (ip >= 0) { pf[n].fd = ip; pf[n].events = POLLOUT; pf[n].revents = 0; n++; }
    if (n == 0 && !limited) break; /* all pipes closed: the blocking reap below */
    if (n == 0) {                   /* the child closed its pipes; it may still be running */
      pid_t w = waitpid(pid, &status, WNOHANG);
      if (w == pid) { reaped = 1; break; }
      if (w < 0 && errno != EINTR) { err = fail(); break; }
    }
    int wait_ms = -1;
    if (limited) {
      int64_t now = now_ms(), left = deadline - now;
      if (left <= 0) {
        if (stage == 2) break; /* give up on the pipes; the child got SIGKILL */
        int sig = stage == 0 ? SIGTERM : SIGKILL;
        if (kill(-pid, sig) != 0) kill(pid, sig);
        stage++;
        deadline = now + EC_RUN_GRACE_MS;
        continue;
      }
      int64_t cap = n == 0 ? 10 : 1000000; /* without pipes, poll the child every 10 ms */
      wait_ms = (int)(left < cap ? left : cap);
    }
    if (n == 0) {
      if (poll(pf, 0, wait_ms) < 0 && errno != EINTR) { err = fail(); break; }
      continue;
    }
    if (poll(pf, n, wait_ms) < 0) {
      if (errno == EINTR) continue;
      err = fail();
      break;
    }
    for (nfds_t i = 0; i < n; i++) {
      if (!pf[i].revents) continue;
      if (pf[i].fd == ip) { /* the child's stdin: feed what is left; done or closed by it: close ours */
        size_t chunk = slen - soff < sizeof buf ? slen - soff : sizeof buf;
        ssize_t w = write(ip, sdata + soff, chunk);
        if (w < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (w < 0) { close_fd(&ip); continue; } /* EPIPE: it stopped reading; its exit status says why */
        soff += (size_t)w;
        if (soff >= slen) close_fd(&ip);
        continue;
      }
      ssize_t r = read(pf[i].fd, buf, sizeof buf);
      if (r < 0 && (errno == EINTR || errno == EAGAIN)) continue;
      int *fd = pf[i].fd == op ? &op : &ep;
      if (r <= 0) { close_fd(fd); continue; }
      if (fd == &op) {
        out_put(buf, (size_t)r);
      } else {
        reserve(&eb, &ecap, elen + (size_t)r);
        memcpy(eb + elen, buf, (size_t)r);
        elen += (size_t)r;
      }
    }
  }
  close_fd(&ip);
  close_fd(&op);
  close_fd(&ep);
  if (!reaped) {
    if (err && (!limited || kill(-pid, SIGKILL) != 0)) kill(pid, SIGKILL);
    pid_t w;
    while ((w = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {}
    if (w < 0 && !err) err = fail();
  }
  if (err) {
    free(eb);
    return err;
  }
  uint64_t olen = (uint64_t)(out_len - 8);
  for (int i = 0; i < 8; i++) out_p[i] = (unsigned char)(olen >> (8 * i));
  out_put(eb, elen);
  free(eb);
  if (stage > 0) return EC_RUN_TIMEOUT;
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

/* Run argv = in[0..] (searched on PATH); contract in ABI.md "Running a program".
   out_mode / err_mode: 0 inherit, 1 capture. timeout_ms > 0: SIGTERM the child's process
   group at the deadline, SIGKILL after EC_RUN_GRACE_MS. Returns the exit code, 128+signal,
   EC_RUN_TIMEOUT, or -errno. out = 8-byte little-endian stdout length, stdout, stderr. */
EC_FN(int64_t, ec_run, (int32_t out_mode, int32_t err_mode, int64_t timeout_ms)) {
  if (in_len == 0 || out_mode < 0 || out_mode > 1 || err_mode < 0 || err_mode > 1) return -EINVAL;
  int argc = 0;
  while (arg(argc)) argc++;
  int64_t r = run_impl(out_mode, err_mode, timeout_ms, 0, argc, 0, 0, NULL, 0);
  if (r < 0) out_len = 0;
  return r;
}

/* ec_run with the options of ec_spawn_ex: flags 1 new session, 4 the environment is only the given
   entries, 8 a working directory, 16 the child's stdin is the data at the end of `in` (else it is ours).
   `in` = argc argument strings, envc `NAME=value` strings, the directory when flag 8, each followed by
   NUL, then (flag 16) the stdin bytes to the end. On a failure to start: `-errno` and out = the step
   (ec_spawn_ex); otherwise as ec_run. A child that does not read all its input, or exits first, is not
   an error: its exit status is the result. */
EC_FN(int64_t, ec_run_ex, (int32_t out_mode, int32_t err_mode, int64_t timeout_ms, int32_t flags, int32_t argc, int32_t envc)) {
  out_len = 0;
  if (out_mode < 0 || out_mode > 1 || err_mode < 0 || err_mode > 1 || argc < 1 || envc < 0) return -EINVAL;
  if (argc > SPAWN_MAX_STRINGS || envc > SPAWN_MAX_STRINGS) return -EINVAL;
  if (flags < 0 || (flags & ~(SPAWN_NEW_SESSION | SPAWN_CLEAR_ENV | SPAWN_CWD | 16))) return -EINVAL;
  int nstr = argc + envc + ((flags & SPAWN_CWD) ? 1 : 0);
  size_t pos = 0;
  for (int k = 0; k < nstr; k++) { /* past the NUL that ends each string */
    while (pos < in_len && in_p[pos]) pos++;
    if (pos >= in_len) return -EINVAL;
    pos++;
  }
  size_t slen = (flags & 16) ? in_len - pos : 0;
  if (!(flags & 16) && pos != in_len) return -EINVAL;
  unsigned char *data = NULL;
  if (slen) {
    data = malloc(slen);
    if (!data) return -ENOMEM;
    memcpy(data, in_p + pos, slen);
  }
  in_len = pos - 1; /* the strings as ec_spawn_ex takes them: separated, none after the last */
  in_p[in_len] = 0;
  int64_t r = run_impl(out_mode, err_mode, timeout_ms, flags, argc, envc, (flags & 16) != 0, data, slen);
  free(data);
  return r;
}

/* setsid(2): this process leads a new session and group; the new id. */
EC_FN(int64_t, ec_setsid, (void)) {
  pid_t r = setsid();
  return r < 0 ? fail() : (int64_t)r;
}

/* setpgid(2): process pid (0: this one) joins group pgid (0: its own pid). */
EC_FN(int64_t, ec_setpgid, (int32_t pid, int32_t pgid)) { return setpgid((pid_t)pid, (pid_t)pgid) == 0 ? 0 : fail(); }

/* getpgid(2): the group of pid (0: this process). */
EC_FN(int64_t, ec_getpgid, (int32_t pid)) {
  pid_t r = getpgid((pid_t)pid);
  return r < 0 ? fail() : (int64_t)r;
}

/* waitpid(pid) (pid -1: any child). 0..255 exit code, 256 + Eider signal number if a signal
   killed it, -EAGAIN if nohang != 0 and it is still running. out = the reaped pid (4 bytes
   LE). EINTR is retried. */
EC_FN(int64_t, ec_wait, (int32_t pid, int32_t nohang)) {
  int st = 0;
  pid_t r;
  out_len = 0;
  do r = waitpid((pid_t)pid, &st, nohang ? WNOHANG : 0); while (r < 0 && errno == EINTR);
  if (r < 0) return fail();
  if (r == 0) return -EAGAIN;
  out_u32((uint32_t)r);
  if (WIFEXITED(st)) return WEXITSTATUS(st);
  return 256 + sig_portable(WTERMSIG(st));
}

/* kill(2) with an Eider signal number (0: only check that pid exists). */
EC_FN(int64_t, ec_kill, (int32_t pid, int32_t sig)) {
  int n = sig_native(sig);
  if (n < 0) return -EINVAL;
  return kill((pid_t)pid, n) == 0 ? 0 : fail();
}

EC_FN(int64_t, ec_getpid, (void)) { return (int64_t)getpid(); }

// ---- atomic cells (ABI.md "Atomic cells")
//
// A cell is a 64-bit integer that every thread may read and change with atomic operations.
// Eider holds it by a handle, never a pointer: (generation << 32) | index, always > 0. Cells
// live in chunks that are allocated once and never freed or moved, so an operation on any
// handle touches valid memory; a handle whose generation doesn't match its cell (freed, or
// never made) ends the process with a runtime error rather than reading another cell.
// The generation is odd while the cell is in use and even while it is free; a slot whose
// generation would no longer fit 31 bits is retired instead of reused.

#define EC_CELL_CHUNK 4096
#define EC_CELL_CHUNKS 4096 /* at most 16M cells at once */

typedef struct {
  _Atomic(int64_t) v;
  _Atomic(uint32_t) gen;
  uint32_t next_free; /* under cell_mu, while free */
} ec_cell;

static ec_cell *_Atomic cell_chunks[EC_CELL_CHUNKS];
static pthread_mutex_t cell_mu = PTHREAD_MUTEX_INITIALIZER;
static uint32_t cell_used;           /* slots handed out so far (under cell_mu) */
static uint32_t cell_free = UINT32_MAX; /* free list head (under cell_mu) */

static memory_order cell_mo_rmw(int32_t o) {
  return o == 0 ? memory_order_relaxed : o == 1 ? memory_order_acquire : o == 2 ? memory_order_release
       : o == 3 ? memory_order_acq_rel : memory_order_seq_cst;
}
static memory_order cell_mo_load(int32_t o) {
  return o == 0 ? memory_order_relaxed : o == 1 ? memory_order_acquire : memory_order_seq_cst;
}
static memory_order cell_mo_store(int32_t o) {
  return o == 0 ? memory_order_relaxed : o == 2 ? memory_order_release : memory_order_seq_cst;
}
static memory_order cell_mo_fail(int32_t o) {
  return o == 0 || o == 2 ? memory_order_relaxed : o == 1 || o == 3 ? memory_order_acquire : memory_order_seq_cst;
}

static ec_cell *cell_slot(uint32_t i) {
  ec_cell *c = atomic_load_explicit(&cell_chunks[i / EC_CELL_CHUNK], memory_order_acquire);
  return c ? &c[i % EC_CELL_CHUNK] : NULL;
}

/* The cell of handle h, or the end of the process. */
static ec_cell *cell_of(int64_t h) {
  ec_cell *c = NULL;
  if (h > 0) {
    uint32_t i = (uint32_t)(h & 0xffffffff), g = (uint32_t)(h >> 32);
    if (i / EC_CELL_CHUNK < EC_CELL_CHUNKS) c = cell_slot(i);
    if (c && (atomic_load_explicit(&c->gen, memory_order_acquire) != g || !(g & 1))) c = NULL; /* an odd generation: in use */
  }
  if (!c) {
    fflush(stdout);
    fputs("eider: runtime error: invalid atomic handle (freed, or not made by atomic.new)\n", stderr);
    exit(101);
  }
  return c;
}

/* A new cell holding v: its handle (> 0), or -ENOMEM. */
EC_FN(int64_t, ec_atomic_new, (int64_t v)) {
  pthread_mutex_lock(&cell_mu);
  uint32_t i;
  ec_cell *c;
  if (cell_free != UINT32_MAX) {
    i = cell_free;
    c = cell_slot(i);
    cell_free = c->next_free;
  } else {
    if (cell_used == (uint32_t)EC_CELL_CHUNK * EC_CELL_CHUNKS) {
      pthread_mutex_unlock(&cell_mu);
      return -ENOMEM;
    }
    i = cell_used;
    c = cell_slot(i);
    if (!c) {
      ec_cell *chunk = calloc(EC_CELL_CHUNK, sizeof *chunk);
      if (!chunk) {
        pthread_mutex_unlock(&cell_mu);
        return -ENOMEM;
      }
      for (uint32_t k = 0; k < EC_CELL_CHUNK; k++) {
        atomic_init(&chunk[k].v, 0);
        atomic_init(&chunk[k].gen, 0);
      }
      atomic_store_explicit(&cell_chunks[i / EC_CELL_CHUNK], chunk, memory_order_release);
      c = &chunk[i % EC_CELL_CHUNK];
    }
    cell_used++;
  }
  atomic_store_explicit(&c->v, v, memory_order_relaxed);
  uint32_t g = atomic_load_explicit(&c->gen, memory_order_relaxed) + 1; /* even -> odd: in use */
  atomic_store_explicit(&c->gen, g, memory_order_release);
  pthread_mutex_unlock(&cell_mu);
  return (int64_t)((uint64_t)g << 32 | i);
}

/* Frees the cell of h: 0, or -EINVAL if h is not a cell in use (nothing changes). */
EC_FN(int64_t, ec_atomic_free, (int64_t h)) {
  if (h <= 0) return -EINVAL;
  uint32_t i = (uint32_t)(h & 0xffffffff), g = (uint32_t)(h >> 32);
  if (i / EC_CELL_CHUNK >= EC_CELL_CHUNKS) return -EINVAL;
  pthread_mutex_lock(&cell_mu);
  ec_cell *c = i < cell_used ? cell_slot(i) : NULL;
  if (!c || atomic_load_explicit(&c->gen, memory_order_relaxed) != g || !(g & 1)) { /* odd: in use; a free slot's even generation is not a handle */
    pthread_mutex_unlock(&cell_mu);
    return -EINVAL;
  }
  atomic_store_explicit(&c->gen, g + 1, memory_order_release); /* odd -> even: free */
  if (g + 1 < 0x7ffffffe) {                                   /* else retired */
    c->next_free = cell_free;
    cell_free = i;
  }
  pthread_mutex_unlock(&cell_mu);
  return 0;
}

/* order (here and below): 0 relaxed, 1 acquire, 2 release, 3 acquire-release, 4 sequentially
   consistent; one that doesn't apply to the operation, or an unknown number, is sequentially
   consistent. */
EC_FN(int64_t, ec_atomic_load, (int64_t h, int32_t order)) {
  return atomic_load_explicit(&cell_of(h)->v, cell_mo_load(order));
}

EC_FN(int64_t, ec_atomic_store, (int64_t h, int64_t v, int32_t order)) {
  atomic_store_explicit(&cell_of(h)->v, v, cell_mo_store(order));
  return 0;
}

/* The previous value; the cell becomes v. */
EC_FN(int64_t, ec_atomic_swap, (int64_t h, int64_t v, int32_t order)) {
  return atomic_exchange_explicit(&cell_of(h)->v, v, cell_mo_rmw(order));
}

/* The previous value; the cell becomes previous + n, wrapping (two's complement). */
EC_FN(int64_t, ec_atomic_add, (int64_t h, int64_t n, int32_t order)) {
  return atomic_fetch_add_explicit(&cell_of(h)->v, n, cell_mo_rmw(order));
}

/* If the cell holds expected it becomes desired. The value it held (== expected: done). */
EC_FN(int64_t, ec_atomic_cas, (int64_t h, int64_t expected, int64_t desired, int32_t order)) {
  int64_t e = expected;
  atomic_compare_exchange_strong_explicit(&cell_of(h)->v, &e, desired, cell_mo_rmw(order), cell_mo_fail(order));
  return e;
}

/* ---- profiling control (core/ABI.md "Profiling"). A program built with `--profile` links the
   runtime's profiler (core/eider_prof.c), which registers itself here when it starts; any
   other program has no profiler, and every call answers -ENOSYS. The core does no profiling
   itself: it forwards the call and the input buffer (a path, a label's key and value). */
typedef int64_t (*ec_prof_fn)(int32_t op, int64_t arg, const unsigned char *in, size_t len);
_Atomic(ec_prof_fn) ec_prof_hook;

EC_FN(int64_t, ec_prof, (int32_t op, int64_t arg)) {
  ec_prof_fn h = atomic_load(&ec_prof_hook);
  if (!h) return -ENOSYS;
  reserve(&in_p, &in_cap, 1);
  in_p[in_len] = 0;
  return h(op, arg, in_p, in_len);
}

/* ---- math (core/ABI.md "Math"): one libm call each, on doubles; no state, no buffers, no
   errors (a domain error is a NaN, an overflow an infinity: IEEE). std/math is built on these
   and on the bit casts below. libm is a weak reference here: a program that never calls
   std/math (the seed's cc-only bootstrap, a C consumer of an Eider library's .a) links without
   -lm, and `eiderc build` adds it for every Eider program. */
/* A static link takes no archive member for a weak reference, so there every function would be
   missing and every result a NaN (#284): with EC_STATIC_LIBM (`eiderc build` defines it for a
   static link: --target, or -static in EIDER_CFLAGS) the references are ordinary ones, and the
   link needs -lm. */
#ifdef EC_STATIC_LIBM
#define EC_LIBM(f) 1
#else
#define EC_LIBM(f) f
#pragma weak sqrt
#pragma weak cbrt
#pragma weak exp
#pragma weak exp2
#pragma weak expm1
#pragma weak log
#pragma weak log2
#pragma weak log10
#pragma weak log1p
#pragma weak sin
#pragma weak cos
#pragma weak tan
#pragma weak asin
#pragma weak acos
#pragma weak atan
#pragma weak sinh
#pragma weak cosh
#pragma weak tanh
#pragma weak asinh
#pragma weak acosh
#pragma weak atanh
#pragma weak floor
#pragma weak ceil
#pragma weak trunc
#pragma weak round
#pragma weak rint
#pragma weak pow
#pragma weak atan2
#pragma weak hypot
#pragma weak fmod
#pragma weak fma
#endif
EC_FN(double, ec_m_sqrt, (double x)) { return EC_LIBM(sqrt) ? sqrt(x) : (double)NAN; }
EC_FN(double, ec_m_cbrt, (double x)) { return EC_LIBM(cbrt) ? cbrt(x) : (double)NAN; }
EC_FN(double, ec_m_exp, (double x)) { return EC_LIBM(exp) ? exp(x) : (double)NAN; }
EC_FN(double, ec_m_exp2, (double x)) { return EC_LIBM(exp2) ? exp2(x) : (double)NAN; }
EC_FN(double, ec_m_expm1, (double x)) { return EC_LIBM(expm1) ? expm1(x) : (double)NAN; }
EC_FN(double, ec_m_log, (double x)) { return EC_LIBM(log) ? log(x) : (double)NAN; }
EC_FN(double, ec_m_log2, (double x)) { return EC_LIBM(log2) ? log2(x) : (double)NAN; }
EC_FN(double, ec_m_log10, (double x)) { return EC_LIBM(log10) ? log10(x) : (double)NAN; }
EC_FN(double, ec_m_log1p, (double x)) { return EC_LIBM(log1p) ? log1p(x) : (double)NAN; }
EC_FN(double, ec_m_sin, (double x)) { return EC_LIBM(sin) ? sin(x) : (double)NAN; }
EC_FN(double, ec_m_cos, (double x)) { return EC_LIBM(cos) ? cos(x) : (double)NAN; }
EC_FN(double, ec_m_tan, (double x)) { return EC_LIBM(tan) ? tan(x) : (double)NAN; }
EC_FN(double, ec_m_asin, (double x)) { return EC_LIBM(asin) ? asin(x) : (double)NAN; }
EC_FN(double, ec_m_acos, (double x)) { return EC_LIBM(acos) ? acos(x) : (double)NAN; }
EC_FN(double, ec_m_atan, (double x)) { return EC_LIBM(atan) ? atan(x) : (double)NAN; }
EC_FN(double, ec_m_sinh, (double x)) { return EC_LIBM(sinh) ? sinh(x) : (double)NAN; }
EC_FN(double, ec_m_cosh, (double x)) { return EC_LIBM(cosh) ? cosh(x) : (double)NAN; }
EC_FN(double, ec_m_tanh, (double x)) { return EC_LIBM(tanh) ? tanh(x) : (double)NAN; }
EC_FN(double, ec_m_asinh, (double x)) { return EC_LIBM(asinh) ? asinh(x) : (double)NAN; }
EC_FN(double, ec_m_acosh, (double x)) { return EC_LIBM(acosh) ? acosh(x) : (double)NAN; }
EC_FN(double, ec_m_atanh, (double x)) { return EC_LIBM(atanh) ? atanh(x) : (double)NAN; }
EC_FN(double, ec_m_floor, (double x)) { return EC_LIBM(floor) ? floor(x) : (double)NAN; }
EC_FN(double, ec_m_ceil, (double x)) { return EC_LIBM(ceil) ? ceil(x) : (double)NAN; }
EC_FN(double, ec_m_trunc, (double x)) { return EC_LIBM(trunc) ? trunc(x) : (double)NAN; }
EC_FN(double, ec_m_round, (double x)) { return EC_LIBM(round) ? round(x) : (double)NAN; }
EC_FN(double, ec_m_rint, (double x)) { return EC_LIBM(rint) ? rint(x) : (double)NAN; }
EC_FN(double, ec_m_pow, (double x, double y)) { return EC_LIBM(pow) ? pow(x, y) : (double)NAN; }
EC_FN(double, ec_m_atan2, (double x, double y)) { return EC_LIBM(atan2) ? atan2(x, y) : (double)NAN; }
EC_FN(double, ec_m_hypot, (double x, double y)) { return EC_LIBM(hypot) ? hypot(x, y) : (double)NAN; }
EC_FN(double, ec_m_fmod, (double x, double y)) { return EC_LIBM(fmod) ? fmod(x, y) : (double)NAN; }
EC_FN(double, ec_m_fma, (double x, double y, double z)) { return EC_LIBM(fma) ? fma(x, y, z) : (double)NAN; }
EC_FN(uint64_t, ec_f64_bits, (double x)) {
  uint64_t b;
  memcpy(&b, &x, 8);
  return b;
}
EC_FN(double, ec_f64_from_bits, (uint64_t b)) {
  double x;
  memcpy(&x, &b, 8);
  return x;
}
EC_FN(uint32_t, ec_f32_bits, (float x)) {
  uint32_t b;
  memcpy(&b, &x, 4);
  return b;
}
EC_FN(float, ec_f32_from_bits, (uint32_t b)) {
  float x;
  memcpy(&x, &b, 4);
  return x;
}

#include "eider_sandbox.inc"
