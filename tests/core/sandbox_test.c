// Tests for the runtime capability sandbox (core/eider_sandbox.inc; docs/design/runtime-sandbox.md,
// #84). Built with eider_rt.c and eider_core.c; run by tests/core/run.sh on Linux.
//
// Each case runs in a process of its own (the program re-executes itself with the case's name):
// a sandbox cannot be taken off again, and most cases end with the process being stopped. The
// case calls ec_sandbox with a capability set, as the generated `main` of a `--sandbox` program
// does, and then reaches for the system through the core's own functions, which is what
// unmanaged code or a bug below the compiler's checks would do (Eider code without the
// capability does not compile). The parent checks how the case ended and what it wrote to stderr.
//
// Where the kernel refuses a seccomp filter (a container's policy) the cases that need one are
// skipped with the reason; the Landlock cases are skipped where the kernel has no Landlock. What
// was skipped is in the last line.
#define _GNU_SOURCE 1

#include "../../core/eider_rt.h"

#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

void ec_sandbox(uint64_t caps);
int64_t ec_sandbox_state(void);
void ec_in_set(const uint8_t *p, uint64_t n);
void ec_in_append(const uint8_t *p, uint64_t n);
int64_t ec_out_len(void);
int64_t ec_out_copy(uint8_t *dst, uint64_t n, int64_t from);
int64_t ec_args(void);
int64_t ec_fd_open(int32_t flags, int32_t mode);
int64_t ec_fd_close(int32_t fd);
int64_t ec_fd_pread(int32_t fd, int64_t max, int64_t off);
int64_t ec_fd_stat(int32_t fd);
int64_t ec_read_file(void);
int64_t ec_write_file(int32_t append);
int64_t ec_mkdir(void);
int64_t ec_remove(void);
int64_t ec_list_dir(void);
int64_t ec_pipe(void);
int64_t ec_random(int64_t n, int32_t nonblock);
int64_t ec_sleep_ns(int64_t ns);
int64_t ec_sock_open(int32_t family, int32_t type, int32_t nonblock);
int64_t ec_netlink_open(int32_t protocol, int32_t nsfd);
int64_t ec_parker_new(void);
int64_t ec_parker_park_ns(int64_t h, int64_t timeout_ns);
int64_t ec_signal_set(int32_t sig, int32_t how);
int64_t ec_io_uring(int32_t q);

#define IO 1u
#define CLOCK 2u
#define FS 4u
#define NET 8u
#define THREADS 16u
#define FFI 32u
#define SYSADMIN 512u
#define UNMANAGED 65536u
#define SB_SECCOMP 1
#define SB_COARSE 2
#define SB_CHILDREN 4
#define SB_LANDLOCK 8
#define SB_OFF 16
#define SB_NOTHING 32

static int failures, checks;
static void check(int ok, const char *what, int line) {
  checks++;
  if (!ok) {
    failures++;
    fprintf(stderr, "FAIL sandbox_test.c:%d: %s\n", line, what);
  }
}
#define CHECK(c) check((c) ? 1 : 0, #c, __LINE__)
#define EQI(e, want) check((int64_t)(e) == (int64_t)(want), #e " == " #want, __LINE__)

static char dir[200];  /* the parent's scratch directory (EIDER_SB_DIR in a case) */
static char path[300]; /* a file in it that exists */

static void set_path(const char *p) { ec_in_set((const uint8_t *)p, strlen(p)); }
static void set_path_data(const char *p, const char *d) {
  ec_in_set((const uint8_t *)p, strlen(p) + 1);
  ec_in_append((const uint8_t *)d, strlen(d));
}

/* "Seccomp_filters:" of /proc/self/status (-1 if it cannot be read: an older kernel, or a sandbox) */
static int filters(void) {
  FILE *f = fopen("/proc/self/status", "r");
  if (!f) return -1;
  char line[200];
  int n = -1;
  while (fgets(line, sizeof line, f))
    if (strncmp(line, "Seccomp_filters:", 16) == 0) n = atoi(line + 16);
  fclose(f);
  return n;
}

static int landlock_abi(void) {
  long v = syscall(444 /* landlock_create_ruleset */, NULL, (size_t)0, 1u);
  return v < 0 ? 0 : (int)v;
}

// ---- what a sandboxed program must still be able to do, whatever it declares

static void *work(void *arg) {
  int *n = arg;
  /* waits that go through the reactor (or the thread's own poll), a parker with a timeout */
  ec_sleep_ns(2000000);
  int64_t pk = ec_parker_new();
  if (pk >= 0) ec_parker_park_ns(pk, 1000000);
  unsigned char *m = malloc(1 << 20); /* a mapping of its own */
  if (m) {
    memset(m, 1, 1 << 20);
    *n += m[4096];
    free(m);
  }
  return NULL;
}

static void runtime_works(void) {
  /* spawn (tasks, or threads with EIDER_TASKS=threads), join, the workers and the monitor */
  enum { N = 24 };
  static ei_thread th[N];
  static int got[N];
  for (int i = 0; i < N; i++) ei_thread_start(&th[i], work, &got[i]);
  int sum = 0;
  for (int i = 0; i < N; i++) {
    ei_thread_join(&th[i]);
    ei_thread_destroy(&th[i]);
    sum += got[i];
  }
  EQI(sum, N);
  /* a thread of its own */
  ei_thread d;
  int one = 0;
  ei_spawn_dedicated();
  ei_thread_start(&d, work, &one);
  ei_thread_join(&d);
  ei_thread_destroy(&d);
  EQI(one, 1);
  /* pipes, randomness, signals, the clock, stdio */
  EQI(ec_pipe(), 0);
  EQI(ec_random(16, 0), 16);
  EQI(ec_signal_set(10 /* SIGUSR1 */, 2), 0);
  CHECK(ei_now_ms() > 0);
  printf("printed under the sandbox\n");
  fflush(stdout);
  /* the arguments: read from /proc before the sandbox closed it */
  EQI(ec_args(), 0);
  CHECK(ec_out_len() > 0);
}

/* a task that reads and writes a file: through io_uring where the sandbox leaves it */
static void *file_task(void *arg) {
  int *ok = arg;
  char p[400];
  snprintf(p, sizeof p, "%s/task-file", dir);
  set_path_data(p, "written by a task");
  int64_t w = ec_write_file(0);
  set_path(p);
  int64_t r = ec_read_file();
  set_path(p);
  int64_t rm = ec_remove();
  *ok = w == 0 && r == 17 && rm == 0;
  return NULL;
}

static void files_work(void) {
  ei_thread t;
  int ok = 0;
  ei_thread_start(&t, file_task, &ok);
  ei_thread_join(&t);
  ei_thread_destroy(&t);
  EQI(ok, 1);
  char p[400];
  snprintf(p, sizeof p, "%s/made-dir", dir);
  set_path(p);
  EQI(ec_mkdir(), 0);
  set_path(dir);
  EQI(ec_list_dir(), 0);
  set_path(p);
  EQI(ec_remove(), 0);
  set_path(path);
  int64_t fd = ec_fd_open(0, 0);
  CHECK(fd >= 0);
  EQI(ec_fd_stat((int32_t)fd), 0);
  EQI(ec_fd_pread((int32_t)fd, 4, 0), 4);
  EQI(ec_fd_close((int32_t)fd), 0);
}

static void tcp_works(void) {
  /* a listener and a connection over loopback, and a name looked up */
  int ls = socket(AF_INET, SOCK_STREAM, 0);
  CHECK(ls >= 0);
  struct sockaddr_in a;
  memset(&a, 0, sizeof a);
  a.sin_family = AF_INET;
  a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  EQI(bind(ls, (struct sockaddr *)&a, sizeof a), 0);
  EQI(listen(ls, 4), 0);
  socklen_t al = sizeof a;
  EQI(getsockname(ls, (struct sockaddr *)&a, &al), 0);
  int c = socket(AF_INET, SOCK_STREAM, 0);
  EQI(connect(c, (struct sockaddr *)&a, sizeof a), 0);
  int s = accept(ls, NULL, NULL);
  CHECK(s >= 0);
  EQI(send(c, "hi", 2, 0), 2);
  char b[4];
  EQI(recv(s, b, sizeof b, 0), 2);
  close(s);
  close(c);
  close(ls);
  struct addrinfo *ai = NULL;
  EQI(getaddrinfo("localhost", NULL, NULL, &ai), 0);
  if (ai) freeaddrinfo(ai);
}

// ---- the cases

static int finish(const char *name) {
  printf("case %s: %d checks, %d failed\n", name, checks, failures);
  return failures ? 1 : 0;
}

/* The case `name` in this process. Cases named die-* are expected not to return. */
static int run_case(const char *name) {
  const char *d = getenv("EIDER_SB_DIR");
  snprintf(dir, sizeof dir, "%s", d ? d : "/tmp");
  snprintf(path, sizeof path, "%s/exists", dir);
  ei_set_file("sandbox_test");
  char p[400];
  snprintf(p, sizeof p, "%s/new-file", dir);

  if (strcmp(name, "probe") == 0) {
    /* is there a seccomp filter to be had here at all? (the parent's question) */
    ec_sandbox(IO);
    return ec_sandbox_state() & SB_SECCOMP ? 0 : 3;
  }
  if (strcmp(name, "none") == 0) {
    /* (d) a program built without --sandbox never calls ec_sandbox: nothing is installed */
    int before = filters();
    int nnp = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0);
    runtime_works();
    files_work();
    EQI(ec_sandbox_state(), 0);
    EQI(filters(), before);
    EQI(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0), nnp);
    return finish(name);
  }
  if (strcmp(name, "off") == 0) {
    /* (c) EIDER_SANDBOX=off (set by the parent): asked for, not applied */
    int before = filters();
    int nnp = prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0);
    ec_sandbox(IO);
    EQI(ec_sandbox_state(), SB_OFF);
    EQI(filters(), before);
    EQI(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0), nnp);
    set_path_data(p, "x");
    EQI(ec_write_file(0), 0);
    set_path(p);
    EQI(ec_remove(), 0);
    int64_t s = ec_sock_open(4, 1, 0);
    CHECK(s >= 0);
    return finish(name);
  }
  if (strcmp(name, "io") == 0 || strcmp(name, "io-threads") == 0) {
    /* only `io`: the runtime works; the file system answers "no" to looking, and nothing is there */
    set_path(path);
    int64_t pre = ec_fd_open(0, 0); /* opened before: stays usable */
    int before = filters();
    ec_sandbox(IO | CLOCK | THREADS);
    CHECK(ec_sandbox_state() & SB_SECCOMP);
    CHECK(!(ec_sandbox_state() & SB_COARSE));
    EQI(prctl(PR_GET_SECCOMP, 0, 0, 0, 0), 2);
    EQI(prctl(PR_GET_NO_NEW_PRIVS, 0, 0, 0, 0), 1);
    CHECK(before < 0 || filters() == -1); /* /proc cannot be read any more */
    runtime_works();
    EQI(ec_fd_pread((int32_t)pre, 4, 0), 4);
    set_path(path);
    EQI(ec_fd_open(0, 0), -EACCES);
    set_path(path);
    EQI(ec_read_file(), -EACCES);
    set_path(dir);
    EQI(ec_list_dir(), -EACCES);
    EQI(ec_io_uring(0), -ENOSYS); /* no ring without fs and net: the core falls back */
    return finish(name);
  }
  if (strcmp(name, "fs") == 0 || strcmp(name, "fs-threads") == 0 || strcmp(name, "fs-nouring") == 0) {
    /* (b) `io, fs`: files work as without the sandbox (in tasks through plain calls: no ring) */
    ec_sandbox(IO | FS | THREADS);
    CHECK(ec_sandbox_state() & SB_SECCOMP);
    runtime_works();
    files_work();
    CHECK(ec_io_uring(0) <= 0); /* -ENOSYS from the filter, or 0 with EIDER_IO_URING=off */
    return finish(name);
  }
  if (strcmp(name, "net") == 0) {
    /* (b) `io, net`: sockets and name lookup work; reading is only for the resolver */
    ec_sandbox(IO | NET | THREADS);
    CHECK(ec_sandbox_state() & SB_SECCOMP);
    runtime_works();
    tcp_works();
    int64_t s = ec_sock_open(4, 1, 0);
    CHECK(s >= 0);
    if (ec_sandbox_state() & SB_LANDLOCK) {
      set_path(path);
      EQI(ec_fd_open(0, 0), -EACCES);
      int h = open("/etc/hosts", O_RDONLY);
      CHECK(h >= 0 || errno == ENOENT);
    }
    return finish(name);
  }
  if (strcmp(name, "all") == 0 || strcmp(name, "all-nouring") == 0) {
    /* (b) `io, fs, net`: everything std reaches, child processes too; refusals are EPERM */
    ec_sandbox(IO | FS | NET | CLOCK | THREADS);
    EQI(ec_sandbox_state() & (SB_SECCOMP | SB_COARSE | SB_CHILDREN), SB_SECCOMP | SB_COARSE | SB_CHILDREN);
    runtime_works();
    files_work();
    tcp_works();
    pid_t pid = fork();
    if (pid == 0) {
      execl("/bin/sh", "sh", "-c", "exit 7", (char *)NULL);
      _exit(127);
    }
    int ws = -1;
    CHECK(waitpid(pid, &ws, 0) == pid && WIFEXITED(ws) && WEXITSTATUS(ws) == 7);
    errno = 0;
    EQI(syscall(SYS_personality, 0xffffffffu), -1); /* a query that otherwise succeeds */
    EQI(errno, EPERM);
    return finish(name);
  }
  if (strcmp(name, "everything") == 0) {
    /* `io, fs, net, sysadmin`: nothing left to enforce, nothing installed */
    int before = filters();
    ec_sandbox(IO | FS | NET | SYSADMIN);
    EQI(ec_sandbox_state(), SB_NOTHING);
    EQI(filters(), before);
    return finish(name);
  }
  if (strcmp(name, "ffi") == 0) {
    /* unmanaged code: a deny-list. A call nobody listed goes through; the groups stay shut */
    ec_sandbox(IO | UNMANAGED);
    EQI(ec_sandbox_state() & (SB_SECCOMP | SB_COARSE | SB_CHILDREN), SB_SECCOMP | SB_COARSE);
    runtime_works();
    errno = 0;
    CHECK(syscall(SYS_getpriority, 0, 0) >= 0 || errno == 0);
    set_path(path);
    EQI(ec_fd_open(0, 0), -EACCES);
    return finish(name);
  }
  if (strcmp(name, "sysadmin") == 0) {
    /* `io, sysadmin`: a netlink socket, and no other */
    ec_sandbox(IO | SYSADMIN);
    int n = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, 0 /* NETLINK_ROUTE */);
    CHECK(n >= 0);
    fputs("netlink ok\n", stderr);
    ec_sock_open(4, 1, 0);
    return 1;
  }
  if (strcmp(name, "report") == 0 || strcmp(name, "strict") == 0) {
    ec_sandbox(IO | CLOCK);
    runtime_works();
    return finish(name);
  }

  /* (a) the refusals: each of these ends the process in ec_sandbox's handler */
  uint64_t caps = IO;
  if (strncmp(name, "die-fs-", 7) == 0) caps = IO | FS;
  if (strncmp(name, "die-net-", 8) == 0) caps = IO | NET;
  if (strncmp(name, "die-ffi-", 8) == 0) caps = IO | FFI;
  ec_sandbox(caps);
  if (!(ec_sandbox_state() & SB_SECCOMP)) return 3;
  const char *what = strrchr(name, '-') + 1;
  if (strcmp(what, "create") == 0) {
    set_path(p);
    ec_fd_open(1 | 4, 0644);
  } else if (strcmp(what, "write") == 0) {
    set_path_data(p, "x");
    ec_write_file(0);
  } else if (strcmp(what, "mkdir") == 0) {
    set_path(p);
    ec_mkdir();
  } else if (strcmp(what, "remove") == 0) {
    set_path(path);
    ec_remove();
  } else if (strcmp(what, "socket") == 0) {
    ec_sock_open(4, 1, 0);
  } else if (strcmp(what, "netlink") == 0) {
    ec_netlink_open(0, -1);
  } else if (strcmp(what, "fork") == 0) {
    if (fork() == 0) _exit(0);
  } else if (strcmp(what, "clone") == 0) {
    /* what fork is to the kernel, without the C library around it */
    if (syscall(SYS_clone, (unsigned long)SIGCHLD, 0L, 0L, 0L, 0L) == 0) _exit(0);
  } else if (strcmp(what, "kill") == 0) {
    kill(getppid(), 0);
  } else if (strcmp(what, "admin") == 0) {
    syscall(SYS_personality, 0xffffffffu);
  } else if (strcmp(what, "unlisted") == 0) {
    syscall(SYS_getpriority, 0, 0);
  } else if (strcmp(what, "tty") == 0) {
    char ch = 'x';
    syscall(SYS_ioctl, 0, 0x5412 /* TIOCSTI */, &ch);
  } else if (strcmp(what, "handler") == 0) {
    /* the handler for the refusal cannot be replaced: the call is refused, and the refusal still ends the program */
    errno = 0;
    if (signal(SIGSYS, SIG_IGN) != SIG_ERR || errno != EPERM) return 1;
    fputs("handler kept\n", stderr);
    ec_sock_open(4, 1, 0);
  } else if (strcmp(what, "buffered") == 0) {
    printf("printed before the refusal"); /* no newline, not flushed: the handler flushes */
    ec_sock_open(4, 1, 0);
#if defined(__x86_64__)
  } else if (strcmp(what, "abi") == 0) {
    /* the 32-bit entry of an x86-64 kernel: getpid by its i386 number */
    long r;
    __asm__ volatile("int $0x80" : "=a"(r) : "a"(20L) : "memory");
    (void)r;
#endif
  }
  fprintf(stderr, "case %s: the call came back\n", name);
  return 1;
}

// ---- the parent

static char self[400];
static int ran, bad, skipped;
static char skips[600];

static void skip(const char *name, const char *why) {
  skipped++;
  printf("skip case %s: %s\n", name, why);
  if (strlen(skips) + strlen(name) + 3 < sizeof skips) {
    if (skips[0]) strcat(skips, ", ");
    strcat(skips, name);
  }
}

/* Runs the case with `env` (NAME=VALUE or NULL) set; its stderr goes to `err`. Returns the exit
   status, or 1000 + the signal that ended it. */
static int spawn_case(const char *name, const char *env, char *err, size_t errn) {
  char ef[400];
  snprintf(ef, sizeof ef, "%s/stderr", dir);
  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    int fd = open(ef, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) dup2(fd, 2);
    if (fd >= 0 && strncmp(name, "die-", 4) == 0) dup2(fd, 1); /* what it printed, in order */
    setenv("EIDER_SB_DIR", dir, 1);
    unsetenv("EIDER_SANDBOX");
    unsetenv("EIDER_TASKS");
    unsetenv("EIDER_IO_URING");
    setenv("EIDER_WORKERS", "3", 1);
    if (env) {
      char kv[100];
      snprintf(kv, sizeof kv, "%s", env);
      char *eq = strchr(kv, '=');
      *eq = 0;
      setenv(kv, eq + 1, 1);
    }
    execl(self, self, name, (char *)NULL);
    _exit(127);
  }
  int ws = -1;
  waitpid(pid, &ws, 0);
  err[0] = 0;
  FILE *f = fopen(ef, "r");
  if (f) {
    size_t n = fread(err, 1, errn - 1, f);
    err[n] = 0;
    fclose(f);
  }
  return WIFEXITED(ws) ? WEXITSTATUS(ws) : 1000 + WTERMSIG(ws);
}

/* The case must exit `code` with `text` (if not NULL) on its stderr. */
static void expect(const char *name, const char *env, int code, const char *text) {
  char err[2000];
  int got = spawn_case(name, env, err, sizeof err);
  ran++;
  if (got != code || (text && !strstr(err, text))) {
    bad++;
    printf("FAIL case %s%s%s: status %d, wanted %d%s%s; stderr:\n%s\n", name, env ? " with " : "", env ? env : "", got, code,
           text ? " and: " : "", text ? text : "", err);
  }
}

int main(int argc, char **argv) {
  if (argc >= 2) return run_case(argv[1]);
  snprintf(self, sizeof self, "%s", argv[0]);
  const char *tmp = getenv("TMPDIR");
  snprintf(dir, sizeof dir, "%s/eider-sandbox-%d", tmp && *tmp ? tmp : "/tmp", (int)getpid());
  if (mkdir(dir, 0700) != 0) {
    perror(dir);
    return 1;
  }
  snprintf(path, sizeof path, "%s/exists", dir);
  FILE *f = fopen(path, "w");
  if (f) {
    fputs("data", f);
    fclose(f);
  }
  char err[2000];

  /* without the sandbox, and with it turned off: these run everywhere */
  expect("none", NULL, 0, NULL);
  expect("off", "EIDER_SANDBOX=off", 0, NULL);
  expect("everything", NULL, 0, NULL);

  int have = spawn_case("probe", NULL, err, sizeof err) == 0;
  int ll = landlock_abi();
  if (!have) {
    static const char *const need[] = {"io", "fs", "net", "all", "ffi", "sysadmin", "report", "strict", "die-*"};
    for (size_t i = 0; i < sizeof need / sizeof need[0]; i++) skip(need[i], "the kernel refuses a seccomp filter here");
    /* the program still runs, unconfined, unless it asked for strict */
    expect("report", "EIDER_SANDBOX=report", 0, "seccomp not applied");
    expect("strict", "EIDER_SANDBOX=strict", 101, "eider: sandbox: cannot apply");
  } else {
    /* (b) programs that declare what they use work as before, in every mode of the runtime */
    expect("io", NULL, 0, NULL);
    expect("io-threads", "EIDER_TASKS=threads", 0, NULL);
    expect("fs", NULL, 0, NULL);
    expect("fs-threads", "EIDER_TASKS=threads", 0, NULL);
    expect("fs-nouring", "EIDER_IO_URING=off", 0, NULL);
    expect("net", NULL, 0, NULL);
    expect("all", NULL, 0, NULL);
    expect("all-nouring", "EIDER_IO_URING=off", 0, NULL);
    expect("ffi", NULL, 0, NULL);
    /* (a) what was not declared cannot be reached: exit 101 and the capability by name */
    expect("die-io-create", NULL, 101, "eider: runtime error: sandbox: system call open"); /* open or openat, by the C library */
    expect("die-io-create", NULL, 101, " needs capability `fs`, which `main` does not declare\n");
    expect("die-io-write", NULL, 101, "needs capability `fs`");
    expect("die-io-mkdir", NULL, 101, "needs capability `fs`");
    expect("die-io-remove", NULL, 101, "needs capability `fs`");
    expect("die-io-socket", NULL, 101, "system call socket needs capability `net`, which `main` does not declare\n");
    expect("die-io-netlink", NULL, 101, "system call socket needs capability `net`");
    expect("die-io-clone", NULL, 101, "system call clone reaches another process, which needs capabilities `io`, `fs` and `net` of `main`\n");
    /* the C library's fork blocks every signal around its system call, so the kernel cannot
       deliver the refusal to the handler: it ends the process with SIGSYS, without the message */
    expect("die-io-fork", NULL, 1000 + SIGSYS, NULL);
    expect("die-io-kill", NULL, 101, "system call kill reaches another process");
    expect("die-io-admin", NULL, 101, "system call personality needs capability `sysadmin`");
    expect("die-io-unlisted", NULL, 101, " is not on the sandbox's list (EIDER_SANDBOX=off turns the sandbox off)\n");
    expect("die-io-tty", NULL, 101, "system call ioctl with this request needs capability `fs`, `net` or `sysadmin`");
    expect("die-io-handler", NULL, 101, "handler kept\neider: runtime error: sandbox: system call socket");
    expect("die-io-buffered", NULL, 101, "printed before the refusaleider: runtime error: sandbox: system call socket");
    expect("die-fs-socket", NULL, 101, "needs capability `net`");
    expect("die-fs-clone", NULL, 101, "reaches another process");
    expect("die-net-create", NULL, 101, "needs capability `fs`");
    expect("die-net-clone", NULL, 101, "reaches another process");
    expect("die-ffi-socket", NULL, 101, "needs capability `net`");
    expect("die-ffi-create", NULL, 101, "needs capability `fs`");
    expect("die-ffi-admin", NULL, 101, "needs capability `sysadmin`");
    expect("die-ffi-tty", NULL, 101, "system call ioctl needs capability `sysadmin`");
    expect("sysadmin", NULL, 101, "netlink ok\neider: runtime error: sandbox: system call socket needs capability `net`");
#if defined(__x86_64__)
    {
      int got = spawn_case("die-io-abi", NULL, err, sizeof err);
      if (got == 1000 + SIGSEGV) skip("die-io-abi", "the kernel has no 32-bit entry");
      else {
        ran++;
        if (got != 101 || !strstr(err, "is of another ABI than the program's")) {
          bad++;
          printf("FAIL case die-io-abi: status %d; stderr:\n%s\n", got, err);
        }
      }
    }
#endif
    /* (c) the opt-out is tested above; the other two settings */
    expect("report", "EIDER_SANDBOX=report", 0, ll ? "eider: sandbox: seccomp allow-list, landlock abi " : "eider: sandbox: seccomp allow-list, landlock not applied, capabilities io clock\n");
    if (ll >= 4) expect("strict", "EIDER_SANDBOX=strict", 0, NULL);
    else expect("strict", "EIDER_SANDBOX=strict", 101, ll ? "eider: sandbox: cannot apply Landlock's TCP rules (ABI 4)" : "eider: sandbox: cannot apply Landlock");
  }
  if (!ll) skip("landlock", "the kernel has no Landlock: the file and TCP rules were not exercised");
  else printf("landlock abi %d: the net case checked the resolver's read-only rules\n", ll);

  char cmd[400];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", dir);
  if (system(cmd) != 0) fprintf(stderr, "cannot remove %s\n", dir);
  printf("%d cases, %d failed, %d skipped%s%s%s\n", ran, bad, skipped, skipped ? " (" : "", skips, skipped ? ")" : "");
  return bad ? 1 : 0;
}
