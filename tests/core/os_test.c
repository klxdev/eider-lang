// Tests for the OS primitives in core/eider_core.c (contract: core/ABI.md): descriptors,
// sockets, name resolution, readiness, time, signals, randomness and processes. Run by
// tests/core/run.sh, like core_test.c. Children are this binary re-executed with
// `child <mode>`.
#if defined(__linux__)
#define _GNU_SOURCE 1
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#elif !defined(__FreeBSD__) && !defined(__OpenBSD__) && !defined(__NetBSD__) && !defined(__DragonFly__)
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* the core functions under test (raw ec_* names, as Eider binds them) */
void ec_in_clear(void);
void ec_in_push(int32_t b);
int64_t ec_out_len(void);
int32_t ec_out_byte(int64_t i);
void ec_errstr(int64_t e);
int32_t ec_err_kind(int64_t e);
int64_t ec_read_fd(int32_t fd, int64_t max);
int64_t ec_fd_open(int32_t flags, int32_t mode);
int64_t ec_fd_close(int32_t fd);
int64_t ec_fd_write(int32_t fd);
int64_t ec_fd_pread(int32_t fd, int64_t max, int64_t off);
int64_t ec_fd_pwrite(int32_t fd, int64_t off);
int64_t ec_fd_seek(int32_t fd, int64_t off, int32_t whence);
int64_t ec_fd_sync(int32_t fd, int32_t data_only);
int64_t ec_fd_truncate(int32_t fd, int64_t len);
int64_t ec_fd_stat(int32_t fd);
int64_t ec_stat(int32_t follow);
int64_t ec_fd_chmod(int32_t fd, int32_t mode);
int64_t ec_statvfs(void);
int64_t ec_run_ex(int32_t out_mode, int32_t err_mode, int64_t timeout_ms, int32_t flags, int32_t argc, int32_t envc);
int64_t ec_spawn_ex(int32_t in_spec, int32_t out_spec, int32_t err_spec, int32_t flags, int32_t argc, int32_t envc);
int64_t ec_setsid(void);
int64_t ec_setpgid(int32_t pid, int32_t pgid);
int64_t ec_getpgid(int32_t pid);
int64_t ec_chmod(int32_t mode);
int64_t ec_write_file_mode(int32_t append, int32_t mode);
int64_t ec_fd_lock(int32_t fd, int32_t op);
int64_t ec_fd_nonblock(int32_t fd, int32_t on);
int64_t ec_fd_dup(int32_t fd);
int64_t ec_pipe(void);
int64_t ec_sock_open(int32_t family, int32_t type, int32_t nonblock);
int64_t ec_sock_pair(int32_t type);
int64_t ec_sock_bind(int32_t fd);
int64_t ec_sock_listen(int32_t fd, int32_t backlog);
int64_t ec_sock_accept(int32_t fd, int32_t nonblock);
int64_t ec_sock_connect(int32_t fd);
int64_t ec_sock_error(int32_t fd);
int64_t ec_sock_shutdown(int32_t fd, int32_t how);
int64_t ec_sock_send(int32_t fd);
int64_t ec_sock_recv(int32_t fd, int64_t max, int32_t peek);
int64_t ec_sock_sendto(int32_t fd, int32_t addr_len);
int64_t ec_sock_recvfrom(int32_t fd, int64_t max);
int64_t ec_sock_name(int32_t fd, int32_t peer);
int64_t ec_sock_setopt(int32_t fd, int32_t opt, int64_t value);
int64_t ec_sock_getopt(int32_t fd, int32_t opt);
int64_t ec_dns_lookup(int32_t family, int32_t socktype, int32_t flags);
int64_t ec_dns_start(int32_t family, int32_t socktype, int32_t flags);
int64_t ec_dns_job_fd(int64_t job);
int64_t ec_dns_finish(int64_t job);
int64_t ec_dns_cancel(int64_t job);
int64_t ec_dns_reverse(int32_t flags);
int64_t ec_poll_new(void);
int64_t ec_poll_ctl(int32_t pfd, int32_t op, int32_t fd, int32_t interest, int64_t token);
int64_t ec_poll_wait(int32_t pfd, int32_t max, int64_t timeout_ms);
int64_t ec_waker_new(void);
int64_t ec_waker_wake(int32_t wfd);
int64_t ec_time_mono_ns(void);
int64_t ec_time_wall_ns(void);
int64_t ec_sleep_ns(int64_t ns);
int64_t ec_signal_fd(void);
int64_t ec_signal_set(int32_t sig, int32_t how);
int64_t ec_signal_mask(int32_t sig, int32_t block);
int64_t ec_random(int64_t n, int32_t nonblock);
int64_t ec_spawn(int32_t in_mode, int32_t out_mode, int32_t err_mode);
int64_t ec_wait(int32_t pid, int32_t nohang);
int64_t ec_kill(int32_t pid, int32_t sig);
int64_t ec_getpid(void);
int64_t ec_fd_wait(int32_t fd, int32_t interest, int64_t timeout_ms);
int64_t ec_fd_wait2(int32_t fd, int32_t interest, int32_t fd2, int32_t interest2, int64_t timeout_ms);
int64_t ec_atomic_new(int64_t v);
int64_t ec_atomic_free(int64_t h);
int64_t ec_atomic_load(int64_t h, int32_t order);
int64_t ec_atomic_store(int64_t h, int64_t v, int32_t order);
int64_t ec_atomic_swap(int64_t h, int64_t v, int32_t order);
int64_t ec_atomic_add(int64_t h, int64_t n, int32_t order);
int64_t ec_atomic_cas(int64_t h, int64_t expected, int64_t desired, int32_t order);

static int failures, checks;
static char self[4096], tmpdir[4096];

static void check(int ok, const char *what, int line) {
  checks++;
  if (!ok) {
    failures++;
    fprintf(stderr, "FAIL os_test.c:%d: %s\n", line, what);
  }
}

#define CHECK(c) check((c) ? 1 : 0, #c, __LINE__)
#define EQI(e, want) check((int64_t)(e) == (int64_t)(want), #e " == " #want, __LINE__)

// ---- buffer helpers

static void push_bytes(const void *p, size_t n) {
  const unsigned char *b = p;
  for (size_t i = 0; i < n; i++) ec_in_push(b[i]);
}

static void push_str(const char *s) { push_bytes(s, strlen(s)); }
static void set_str(const char *s) { ec_in_clear(); push_str(s); }

/* out copied into buf (NUL-terminated); its length */
static size_t take(unsigned char *buf, size_t cap) {
  size_t n = (size_t)ec_out_len();
  if (n >= cap) n = cap - 1;
  for (size_t i = 0; i < n; i++) buf[i] = (unsigned char)ec_out_byte((int64_t)i);
  buf[n] = 0;
  return n;
}

static int out_is(const char *want) {
  size_t n = strlen(want);
  if (ec_out_len() != (int64_t)n) return 0;
  for (size_t i = 0; i < n; i++)
    if (ec_out_byte((int64_t)i) != (unsigned char)want[i]) return 0;
  return 1;
}

static uint64_t out_u64(int64_t at) {
  uint64_t v = 0;
  for (int i = 7; i >= 0; i--) v = v * 256 + (uint64_t)ec_out_byte(at + i);
  return v;
}

static int32_t out_i32(int64_t at) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; i--) v = v * 256 + (uint32_t)ec_out_byte(at + i);
  return (int32_t)v;
}

/* an Eider address in buf: family, port (big-endian), address bytes */
static size_t addr4(unsigned char *a, int port, unsigned b0, unsigned b1, unsigned b2, unsigned b3) {
  a[0] = 4; a[1] = (unsigned char)(port >> 8); a[2] = (unsigned char)port;
  a[3] = (unsigned char)b0; a[4] = (unsigned char)b1; a[5] = (unsigned char)b2; a[6] = (unsigned char)b3;
  return 7;
}

static size_t addr6_loopback(unsigned char *a, int port) {
  memset(a, 0, 23);
  a[0] = 6; a[1] = (unsigned char)(port >> 8); a[2] = (unsigned char)port;
  a[18] = 1;
  return 23;
}

static size_t addr_unix(unsigned char *a, const char *path) {
  a[0] = 1; a[1] = 0; a[2] = 0;
  memcpy(a + 3, path, strlen(path));
  return 3 + strlen(path);
}

static void set_addr(const unsigned char *a, size_t n) {
  ec_in_clear();
  push_bytes(a, n);
}

static int out_port(void) { return ec_out_byte(1) * 256 + ec_out_byte(2); }

static void set_data(const char *s) { set_str(s); }

/* in = argv: self child mode */
static void set_child(const char *mode) {
  ec_in_clear();
  push_str(self);
  ec_in_push(0);
  push_str("child");
  ec_in_push(0);
  push_str(mode);
}

static void write_all(int fd, const char *p, size_t n) {
  while (n > 0) {
    ssize_t w = write(fd, p, n);
    if (w < 0) {
      if (errno == EINTR) continue;
      _exit(90);
    }
    p += w;
    n -= (size_t)w;
  }
}

// ---- children

static int child(const char *mode) {
  if (!strcmp(mode, "echo")) { /* stdin to stdout, then "done" to stderr */
    char b[4096];
    ssize_t r;
    while ((r = read(0, b, sizeof b)) > 0) write_all(1, b, (size_t)r);
    write_all(2, "done", 4);
    return 0;
  }
  if (!strcmp(mode, "sigstate")) { /* SIGPIPE at its default and nothing blocked? */
    struct sigaction sa;
    sigset_t m;
    sigaction(SIGPIPE, NULL, &sa);
    sigprocmask(SIG_SETMASK, NULL, &m);
    int ok = sa.sa_handler == SIG_DFL && !sigismember(&m, SIGTERM) && !sigismember(&m, SIGUSR1);
    struct sigaction t;
    sigaction(SIGTERM, NULL, &t);
    ok = ok && t.sa_handler == SIG_DFL;
    write_all(1, ok ? "clean" : "dirty", 5);
    return 0;
  }
  if (!strcmp(mode, "sleep")) {
    for (;;) pause();
  }
  if (!strcmp(mode, "exit3")) return 3;
  if (!strcmp(mode, "badcell")) { /* an operation on a freed cell ends the process */
    int64_t h = ec_atomic_new(1);
    ec_atomic_free(h);
    printf("before");
    ec_atomic_add(h, 1, 4);
    return 0;
  }
  return 99;
}

// ---- file descriptors

static void path_in(char *buf, size_t cap, const char *name) { snprintf(buf, cap, "%s/%s", tmpdir, name); }

static void test_fd(void) {
  char path[4200];
  unsigned char b[256];
  path_in(path, sizeof path, "fd.txt");
  set_str(path);
  int64_t fd = ec_fd_open(2 | 4 | 16, 0640); /* read-write, create, truncate */
  CHECK(fd >= 3);
  set_data("hello world");
  EQI(ec_fd_write((int32_t)fd), 11);
  EQI(ec_fd_seek((int32_t)fd, 0, 1), 11);
  EQI(ec_fd_seek((int32_t)fd, 0, 0), 0);
  EQI(ec_read_fd((int32_t)fd, 5), 5);
  CHECK(out_is("hello"));
  /* positioned I/O does not move the offset */
  EQI(ec_fd_pread((int32_t)fd, 100, 6), 5);
  CHECK(out_is("world"));
  set_data("W");
  EQI(ec_fd_pwrite((int32_t)fd, 6), 1);
  EQI(ec_fd_seek((int32_t)fd, 0, 1), 5);
  EQI(ec_fd_pread((int32_t)fd, 100, 0), 11);
  CHECK(out_is("hello World"));
  EQI(ec_fd_pread((int32_t)fd, 100, 50), 0); /* past the end */
  EQI(ec_fd_pread((int32_t)fd, 0, 0), -EINVAL);
  EQI(ec_fd_pread((int32_t)fd, 10, -1), -EINVAL);
  EQI(ec_fd_seek((int32_t)fd, -2, 2), 9);
  EQI(ec_fd_seek((int32_t)fd, 0, 7), -EINVAL);
  /* stat: size, kind, mode, mtime */
  EQI(ec_fd_stat((int32_t)fd), 0);
  EQI(ec_out_len(), 40);
  EQI(out_u64(0), 11);
  EQI(out_u64(8), 1);
  EQI(out_u64(16), 0640); /* the umask (022) leaves 0640 alone */
  CHECK(out_u64(32) > 0 && out_u64(32) % 512 == 0); /* 11 bytes written: a block or more is allocated */
  int64_t now = ec_time_wall_ns(), mt = (int64_t)out_u64(24);
  CHECK(mt > now - (int64_t)60 * 1000000000 && mt <= now + 1000000000);
  EQI(ec_fd_chmod((int32_t)fd, 0600), 0);
  EQI(ec_fd_stat((int32_t)fd), 0);
  EQI(out_u64(16), 0600);
  EQI(ec_fd_truncate((int32_t)fd, 5), 0);
  EQI(ec_fd_stat((int32_t)fd), 0);
  EQI(out_u64(0), 5);
  EQI(ec_fd_truncate((int32_t)fd, -1), -EINVAL);
  EQI(ec_fd_sync((int32_t)fd, 0), 0);
  EQI(ec_fd_sync((int32_t)fd, 1), 0);
  /* path stat; a directory; a symlink without following */
  set_str(path);
  EQI(ec_stat(1), 0);
  EQI(out_u64(0), 5);
  set_str(tmpdir);
  EQI(ec_stat(1), 0);
  EQI(out_u64(8), 2);
  char link[4200];
  path_in(link, sizeof link, "fd.link");
  CHECK(symlink(path, link) == 0);
  set_str(link);
  EQI(ec_stat(0), 0);
  EQI(out_u64(8), 4);
  EQI(ec_stat(1), 0);
  EQI(out_u64(8), 1);
  unlink(link);
  set_str("/nonexistent/eider");
  EQI(ec_stat(1), -ENOENT);
  /* flock: per open file, so a second open of the same file conflicts */
  set_str(path);
  int64_t fd2 = ec_fd_open(0, 0);
  CHECK(fd2 >= 3);
  EQI(ec_fd_lock((int32_t)fd, 2), 0);
  int64_t busy = ec_fd_lock((int32_t)fd2, 2 | 4);
  CHECK(busy == -EWOULDBLOCK || busy == -EAGAIN);
  EQI(ec_err_kind(busy), 1);
  EQI(ec_fd_lock((int32_t)fd2, 1 | 4), busy);
  EQI(ec_fd_lock((int32_t)fd, 0), 0);
  EQI(ec_fd_lock((int32_t)fd2, 1 | 4), 0);
  EQI(ec_fd_lock((int32_t)fd, 1 | 4), 0); /* shared locks coexist */
  EQI(ec_fd_lock((int32_t)fd, 3), -EINVAL);
  /* dup shares the offset and is close-on-exec */
  int64_t d = ec_fd_dup((int32_t)fd);
  CHECK(d >= 3 && d != fd);
  CHECK(fcntl((int)d, F_GETFD) & FD_CLOEXEC);
  CHECK(fcntl((int)fd, F_GETFD) & FD_CLOEXEC);
  EQI(ec_fd_seek((int32_t)d, 1, 0), 1);
  EQI(ec_fd_seek((int32_t)fd, 0, 1), 1);
  EQI(ec_fd_close((int32_t)d), 0);
  EQI(ec_fd_close((int32_t)fd2), 0);
  EQI(ec_fd_close((int32_t)fd), 0);
  EQI(ec_fd_close((int32_t)fd), -EBADF);
  /* open flags */
  set_str(path);
  EQI(ec_fd_open(1 | 4 | 8, 0600), -EEXIST);
  EQI(ec_fd_open(3, 0), -EINVAL);
  EQI(ec_fd_open(1 << 12, 0), -EINVAL);
  fd = ec_fd_open(1 | 32, 0); /* write-only, append */
  set_data("++");
  EQI(ec_fd_write((int32_t)fd), 2);
  ec_fd_close((int32_t)fd);
  set_str(path);
  fd = ec_fd_open(0, 0);
  EQI(ec_read_fd((int32_t)fd, 100), 7);
  CHECK(out_is("hello++"));
  ec_fd_close((int32_t)fd);
  set_str(path);
  EQI(ec_fd_open(128, 0), -ENOTDIR);
  set_str("/nonexistent/eider");
  EQI(ec_fd_open(0, 0), -ENOENT);
  unlink(path);
  /* pipes, and non-blocking reads */
  EQI(ec_pipe(), 0);
  EQI(ec_out_len(), 8);
  int r = out_i32(0), w = out_i32(4);
  CHECK(r >= 3 && w >= 3 && (fcntl(r, F_GETFD) & FD_CLOEXEC));
  EQI(ec_fd_nonblock(r, 1), 0);
  CHECK(fcntl(r, F_GETFL) & O_NONBLOCK);
  int64_t again = ec_read_fd(r, 10);
  CHECK(again == -EAGAIN || again == -EWOULDBLOCK);
  set_data("x");
  EQI(ec_fd_write(w), 1);
  EQI(ec_read_fd(r, 10), 1);
  EQI(ec_fd_nonblock(r, 0), 0);
  CHECK(!(fcntl(r, F_GETFL) & O_NONBLOCK));
  /* a write to a pipe with no reader is -EPIPE, not a fatal SIGPIPE */
  ec_fd_close(r);
  set_data("y");
  EQI(ec_fd_write(w), -EPIPE);
  ec_fd_close(w);
  (void)b;
}

// ---- sockets and readiness

typedef struct {
  uint64_t token;
  uint32_t flags;
} Event;

/* wait on poller p; events into ev; their count */
static int wait_events(int p, Event *ev, int max, int64_t timeout_ms) {
  int64_t n = ec_poll_wait(p, max, timeout_ms);
  if (n < 0) return -1;
  CHECK(ec_out_len() == n * 16);
  for (int i = 0; i < n; i++) {
    ev[i].token = out_u64(i * 16);
    ev[i].flags = (uint32_t)out_i32(i * 16 + 8);
  }
  return (int)n;
}

/* A TCP echo over loopback, everything non-blocking, driven by the poller. family 4 or 6. */
static void echo_round(int family) {
  unsigned char a[64];
  size_t an = family == 4 ? addr4(a, 0, 127, 0, 0, 1) : addr6_loopback(a, 0);
  int64_t ls = ec_sock_open(family, 1, 1);
  if (family == 6 && (ls == -EAFNOSUPPORT || ls == -EPROTONOSUPPORT)) {
    printf("skip tcp echo over IPv6: no IPv6 sockets\n");
    return;
  }
  CHECK(ls >= 3);
  CHECK(fcntl((int)ls, F_GETFL) & O_NONBLOCK);
  CHECK(fcntl((int)ls, F_GETFD) & FD_CLOEXEC);
  EQI(ec_sock_setopt((int32_t)ls, 1, 1), 0);
  CHECK(ec_sock_getopt((int32_t)ls, 1) != 0);
  if (family == 6) {
    EQI(ec_sock_setopt((int32_t)ls, 7, 1), 0);
    CHECK(ec_sock_getopt((int32_t)ls, 7) != 0);
  }
  set_addr(a, an);
  int64_t bound = ec_sock_bind((int32_t)ls);
  if (family == 6 && bound == -EADDRNOTAVAIL) {
    printf("skip tcp echo over IPv6: no ::1\n");
    ec_fd_close((int32_t)ls);
    return;
  }
  EQI(bound, 0);
  EQI(ec_sock_listen((int32_t)ls, 16), 0);
  EQI(ec_sock_name((int32_t)ls, 0), 0);
  EQI(ec_out_byte(0), family);
  EQI(ec_out_len(), (int64_t)an);
  int port = out_port();
  CHECK(port > 0);
  int64_t none = ec_sock_accept((int32_t)ls, 1);
  CHECK(none == -EAGAIN || none == -EWOULDBLOCK);

  int64_t p = ec_poll_new();
  CHECK(p >= 3);
  CHECK(fcntl((int)p, F_GETFD) & FD_CLOEXEC);
  int64_t cs = ec_sock_open(family, 1, 1);
  CHECK(cs >= 3);
  EQI(ec_sock_setopt((int32_t)cs, 3, 1), 0);
  CHECK(ec_sock_getopt((int32_t)cs, 3) != 0);
  EQI(ec_sock_setopt((int32_t)cs, 4, 1), 0);
  CHECK(ec_sock_getopt((int32_t)cs, 4) != 0);
  EQI(ec_sock_setopt((int32_t)cs, 5, 65536), 0);
  CHECK(ec_sock_getopt((int32_t)cs, 5) >= 65536);
  CHECK(ec_sock_getopt((int32_t)cs, 6) > 0);
  EQI(ec_sock_setopt((int32_t)cs, 9, 1500), 0);
  EQI(ec_sock_getopt((int32_t)cs, 9), 1500);
  EQI(ec_sock_setopt((int32_t)cs, 9, 0), 0);
  int64_t rp = ec_sock_setopt((int32_t)cs, 2, 1);
  CHECK(rp == 0 || rp == -ENOPROTOOPT);
  EQI(ec_sock_setopt((int32_t)cs, 99, 1), -EINVAL);
  a[1] = (unsigned char)(port >> 8);
  a[2] = (unsigned char)port;
  set_addr(a, an);
  int64_t c = ec_sock_connect((int32_t)cs);
  CHECK(c == 0 || c == -EINPROGRESS);
  CHECK(c == 0 || ec_err_kind(c) == 2);
  EQI(ec_poll_ctl((int32_t)p, 0, (int32_t)ls, 1, 100), 0);
  EQI(ec_poll_ctl((int32_t)p, 0, (int32_t)cs, 2, 200), 0);
  EQI(ec_poll_ctl((int32_t)p, 0, (int32_t)cs, 2, 200), -EEXIST);
  int64_t conn = -1;
  int sent = 0, echoed = 0, got = 0, closed = 0, peer_closed_seen = 0;
  unsigned char buf[64];
  for (int round = 0; round < 50 && !closed; round++) {
    Event ev[8];
    int n = wait_events((int)p, ev, 8, 2000);
    CHECK(n > 0);
    if (n <= 0) break;
    for (int i = 0; i < n; i++) {
      if (ev[i].token == 100 && (ev[i].flags & 1) && conn < 0) {
        conn = ec_sock_accept((int32_t)ls, 1);
        CHECK(conn >= 3);
        EQI(ec_out_byte(0), family); /* the peer's address */
        CHECK(fcntl((int)conn, F_GETFL) & O_NONBLOCK);
        EQI(ec_poll_ctl((int32_t)p, 0, (int32_t)conn, 1, 300), 0);
      } else if (ev[i].token == 200 && (ev[i].flags & 2) && !sent) {
        EQI(ec_sock_error((int32_t)cs), 0); /* the connect succeeded */
        set_data("hello");
        EQI(ec_sock_send((int32_t)cs), 5);
        sent = 1;
        EQI(ec_poll_ctl((int32_t)p, 1, (int32_t)cs, 1, 201), 0); /* now wait to read */
      } else if (ev[i].token == 300 && (ev[i].flags & 1)) {
        int64_t k = ec_sock_recv((int32_t)conn, 64, 0);
        if (k > 0) {
          take(buf, sizeof buf);
          ec_in_clear();
          push_bytes(buf, (size_t)k);
          EQI(ec_sock_send((int32_t)conn), k);
          echoed = 1;
        } else if (k == 0) { /* the client shut down its side */
          if (ev[i].flags & 16) peer_closed_seen = 1;
          EQI(ec_poll_ctl((int32_t)p, 2, (int32_t)conn, 0, 0), 0);
          ec_fd_close((int32_t)conn);
          closed = 1;
        }
      } else if (ev[i].token == 201 && (ev[i].flags & 1) && !got) {
        EQI(ec_sock_recv((int32_t)cs, 64, 1), 5); /* peek leaves the data */
        EQI(ec_sock_recv((int32_t)cs, 64, 0), 5);
        CHECK(out_is("hello"));
        got = 1;
        EQI(ec_sock_name((int32_t)cs, 1), 0);
        EQI(out_port(), port);
        EQI(ec_sock_shutdown((int32_t)cs, 1), 0);
      }
    }
  }
  CHECK(sent && echoed && got && closed);
  CHECK(peer_closed_seen);
  /* the server closed: the client reads end of stream */
  Event ev[8];
  int n = wait_events((int)p, ev, 8, 2000);
  CHECK(n >= 1 && ev[0].token == 201);
  EQI(ec_sock_recv((int32_t)cs, 64, 0), 0);
  EQI(ec_sock_shutdown((int32_t)cs, 5), -EINVAL);
  EQI(ec_poll_ctl((int32_t)p, 2, (int32_t)cs, 0, 0), 0);
  EQI(ec_poll_wait((int32_t)p, 8, 0), 0); /* nothing left registered */
  EQI(ec_poll_wait((int32_t)p, 0, 0), -EINVAL);
  ec_fd_close((int32_t)cs);
  ec_fd_close((int32_t)ls);
  ec_fd_close((int32_t)p);
}

/* the permission bits of path (stat(2)), or -1 */
static int64_t mode_at(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 ? (int64_t)(st.st_mode & 07777) : -1;
}

/* the whole file at path in buf (NUL-terminated) */
static size_t slurp(const char *path, char *buf, size_t cap) {
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  size_t n = fread(buf, 1, cap - 1, f);
  fclose(f);
  buf[n] = 0;
  return n;
}

/* in = path NUL data */
static void set_path_data(const char *path, const char *data) {
  ec_in_clear();
  push_str(path);
  ec_in_push(0);
  push_str(data);
}

static void test_chmod_and_write_mode(void) {
  char path[4200], buf[64];
  path_in(path, sizeof path, "wm.txt");
  /* created with the mode (umask 022 only clears group and other write bits) */
  set_path_data(path, "secret");
  EQI(ec_write_file_mode(0, 0600), 0);
  EQI(mode_at(path), 0600);
  CHECK(slurp(path, buf, sizeof buf) == 6 && !strcmp(buf, "secret"));
  /* an existing file keeps its own mode and is truncated and rewritten */
  CHECK(chmod(path, 0640) == 0);
  set_path_data(path, "x");
  EQI(ec_write_file_mode(0, 0600), 0);
  EQI(mode_at(path), 0640);
  CHECK(slurp(path, buf, sizeof buf) == 1 && !strcmp(buf, "x"));
  /* append: added after the old content, created with the mode when missing */
  set_path_data(path, "yz");
  EQI(ec_write_file_mode(1, 0600), 0);
  CHECK(slurp(path, buf, sizeof buf) == 3 && !strcmp(buf, "xyz"));
  unlink(path);
  set_path_data(path, "new");
  EQI(ec_write_file_mode(1, 0700), 0);
  EQI(mode_at(path), 0700);
  /* an empty data part makes an empty file; a bad mode, a directory and a missing parent fail */
  set_path_data(path, "");
  EQI(ec_write_file_mode(0, 0644), 0);
  EQI(mode_at(path), 0700);
  CHECK(slurp(path, buf, sizeof buf) == 0);
  set_path_data(path, "q");
  EQI(ec_write_file_mode(0, 010000), -EINVAL);
  EQI(ec_write_file_mode(0, -1), -EINVAL);
  set_path_data(tmpdir, "q");
  EQI(ec_write_file_mode(0, 0600), -EISDIR);
  set_path_data("/nonexistent/eider/x", "q");
  EQI(ec_write_file_mode(0, 0600), -ENOENT);
  /* chmod by path, including a file nobody can read (fchmod through a read-only open would fail) */
  set_str(path);
  EQI(ec_chmod(0755), 0);
  EQI(mode_at(path), 0755);
  EQI(ec_chmod(0200), 0);
  EQI(mode_at(path), 0200);
  EQI(ec_chmod(04755), 0);
  EQI(mode_at(path), 04755);
  EQI(ec_chmod(010000), -EINVAL);
  EQI(ec_chmod(-1), -EINVAL);
  EQI(mode_at(path), 04755); /* the bad calls changed nothing */
  set_str("/nonexistent/eider");
  EQI(ec_chmod(0600), -ENOENT);
  unlink(path);
}

/* in = the NULL-terminated strings, NUL-separated (none after the last, as the ABI says) */
static void strs(const char *first, ...) {
  va_list ap;
  va_start(ap, first);
  ec_in_clear();
  for (const char *s = first; s; s = va_arg(ap, const char *)) {
    if (s != first) ec_in_push(0);
    push_str(s);
  }
  va_end(ap);
}

static size_t file_text(const char *path, char *buf, size_t cap) {
  FILE *f = fopen(path, "rb");
  if (!f) return 0;
  size_t n = fread(buf, 1, cap - 1, f);
  fclose(f);
  buf[n] = 0;
  return n;
}

/* a spec: mode, and a descriptor for mode 5 */
#define SPEC(m, fd) ((m) | ((fd) << 8))

static void test_spawn_ex(void) {
  char log[4200], inp[4200], buf[256], dir[4200];
  path_in(log, sizeof log, "console.log");
  path_in(inp, sizeof inp, "input.txt");
  path_in(dir, sizeof dir, "cwd");
  CHECK(mkdir(dir, 0755) == 0);
  /* counts that would overflow the string count are refused, not computed (signed overflow) */
  strs("true", NULL);
  EQI(ec_spawn_ex(0, 0, 0, 0, 2147483647, 2147483647), -EINVAL);
  EQI(ec_spawn_ex(0, 0, 0, 0, 1, 2147483647), -EINVAL);
  EQI(ec_run_ex(0, 0, 0, 0, 2147483647, 2147483647), -EINVAL);
  /* stdout and stderr to one file (2>&1), in order; the child has no shell wrapper around it */
  strs("sh", "-c", "echo out1; echo err1 >&2; echo out2", log, NULL);
  int64_t pid = ec_spawn_ex(0, SPEC(3, 0), 6, 0, 3, 0);
  CHECK(pid > 0);
  EQI(ec_wait((int32_t)pid, 0), 0);
  CHECK(file_text(log, buf, sizeof buf) > 0 && !strcmp(buf, "out1\nerr1\nout2\n"));
  /* append keeps what is there; a file mode truncates */
  strs("echo", "more", log, NULL);
  pid = ec_spawn_ex(0, SPEC(4, 0), 0, 0, 2, 0);
  CHECK(pid > 0);
  EQI(ec_wait((int32_t)pid, 0), 0);
  CHECK(file_text(log, buf, sizeof buf) > 0 && !strcmp(buf, "out1\nerr1\nout2\nmore\n"));
  strs("echo", "fresh", log, NULL);
  pid = ec_spawn_ex(0, SPEC(3, 0), 0, 0, 2, 0);
  EQI(ec_wait((int32_t)pid, 0), 0);
  CHECK(file_text(log, buf, sizeof buf) > 0 && !strcmp(buf, "fresh\n"));
  /* stdin from a file, stdout a pipe */
  {
    FILE *f = fopen(inp, "wb");
    CHECK(f != NULL);
    fputs("from a file\n", f);
    fclose(f);
  }
  strs("cat", inp, NULL);
  pid = ec_spawn_ex(SPEC(3, 0), 2, 0, 0, 1, 0);
  CHECK(pid > 0);
  int out = out_i32(4);
  CHECK(out >= 3);
  EQI(ec_read_fd(out, 64), 12);
  CHECK(out_is("from a file\n"));
  ec_fd_close(out);
  EQI(ec_wait((int32_t)pid, 0), 0);
  /* a descriptor of ours (it stays open and usable), and the same one for stderr */
  set_str(log);
  int64_t lf = ec_fd_open(1 | 4 | 16, 0644);
  CHECK(lf >= 3);
  strs("sh", "-c", "echo a; echo b >&2", NULL);
  pid = ec_spawn_ex(0, SPEC(5, (int)lf), SPEC(5, (int)lf), 0, 3, 0);
  CHECK(pid > 0);
  EQI(ec_wait((int32_t)pid, 0), 0);
  set_str("tail\n");
  EQI(ec_fd_write((int32_t)lf), 5);
  ec_fd_close((int32_t)lf);
  CHECK(file_text(log, buf, sizeof buf) > 0 && !strcmp(buf, "a\nb\ntail\n"));
  strs("echo", "x", NULL);
  EQI(ec_spawn_ex(0, SPEC(5, 999), 0, 0, 2, 0), -EBADF);
  EQI(out_i32(0), 11); /* stage: the descriptor of stream 1 */
  /* environment: added, replacing, and replaced entirely */
  setenv("EIDER_SPAWN_KEEP", "kept", 1);
  setenv("EIDER_SPAWN_OLD", "old", 1);
  strs("sh", "-c", "echo $EIDER_SPAWN_KEEP $EIDER_SPAWN_OLD $EIDER_SPAWN_NEW", "EIDER_SPAWN_OLD=replaced", "EIDER_SPAWN_NEW=added", NULL);
  pid = ec_spawn_ex(0, 2, 0, 0, 3, 2);
  CHECK(pid > 0);
  out = out_i32(4);
  EQI(ec_read_fd(out, 64), 20);
  CHECK(out_is("kept replaced added\n"));
  ec_fd_close(out);
  EQI(ec_wait((int32_t)pid, 0), 0);
  strs("env", "ONLY=1", NULL);
  pid = ec_spawn_ex(0, 2, 0, 4, 1, 1);
  CHECK(pid > 0); /* `env` found on the default path though PATH is not in its environment */
  out = out_i32(4);
  EQI(ec_read_fd(out, 64), 7);
  CHECK(out_is("ONLY=1\n"));
  ec_fd_close(out);
  EQI(ec_wait((int32_t)pid, 0), 0);
  strs("env", "NOEQUALS", NULL);
  EQI(ec_spawn_ex(0, 0, 0, 0, 1, 1), -EINVAL);
  strs("env", "=x", NULL);
  EQI(ec_spawn_ex(0, 0, 0, 0, 1, 1), -EINVAL);
  /* working directory */
  strs("pwd", dir, NULL);
  pid = ec_spawn_ex(0, 2, 0, 8, 1, 0);
  CHECK(pid > 0);
  out = out_i32(4);
  CHECK(ec_read_fd(out, 4096) > 0);
  {
    char want[4300];
    snprintf(want, sizeof want, "%s/cwd\n", tmpdir);
    char *real = realpath(dir, NULL);
    CHECK(real != NULL);
    snprintf(want, sizeof want, "%s\n", real);
    free(real);
    CHECK(out_is(want));
  }
  ec_fd_close(out);
  EQI(ec_wait((int32_t)pid, 0), 0);
  strs("pwd", "/nonexistent/eider", NULL);
  EQI(ec_spawn_ex(0, 0, 0, 8, 1, 0), -ENOENT);
  EQI(out_i32(0), 20);
  /* a failing step is the result with its stage, the child reaped; so is a missing program */
  strs("echo", "x", "/nonexistent/eider/out", NULL);
  EQI(ec_spawn_ex(0, SPEC(3, 0), 0, 0, 2, 0), -ENOENT);
  EQI(out_i32(0), 11);
  strs("echo", "x", "/nonexistent/eider/err", NULL);
  EQI(ec_spawn_ex(0, 0, SPEC(4, 0), 0, 2, 0), -ENOENT);
  EQI(out_i32(0), 12);
  strs("no-such-program-eider", NULL);
  EQI(ec_spawn_ex(0, 0, 0, 0, 1, 0), -ENOENT);
  EQI(out_i32(0), 23);
  CHECK(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD); /* nothing left to reap */
  /* a bad spec, flags or counts */
  strs("echo", NULL);
  EQI(ec_spawn_ex(4, 0, 0, 0, 1, 0), -EINVAL); /* stdin cannot append */
  EQI(ec_spawn_ex(0, 6, 0, 0, 1, 0), -EINVAL); /* only stderr can be stdout */
  EQI(ec_spawn_ex(0, 0, 7, 0, 1, 0), -EINVAL);
  EQI(ec_spawn_ex(0, 0, 0, 16, 1, 0), -EINVAL);
  EQI(ec_spawn_ex(0, 0, 0, 0, 0, 0), -EINVAL);
  EQI(ec_spawn_ex(0, 0, 0, 0, 2, 0), -EINVAL); /* more strings promised than given */
  EQI(ec_spawn_ex(0, 0, 0, 0, 1, 1), -EINVAL);
  EQI(ec_spawn_ex(-1, 0, 0, 0, 1, 0), -EINVAL);
  /* a new session, a new group: read the ids from the child's own /proc/self/stat (fields after
     "(comm) ": state ppid pgrp session) */
  for (int flag = 1; flag <= 2; flag++) {
    strs("cat", "/proc/self/stat", NULL);
    pid = ec_spawn_ex(0, 2, 0, flag, 2, 0);
    CHECK(pid > 0);
    out = out_i32(4);
    CHECK(ec_read_fd(out, 4096) > 0);
    unsigned char o[512];
    take(o, sizeof o);
    char *rp = strrchr((char *)o, ')');
    CHECK(rp != NULL);
    int pp = 0, pg = 0, se = 0;
    char state;
    CHECK(rp && sscanf(rp + 2, "%c %d %d %d", &state, &pp, &pg, &se) == 4);
    CHECK(pg == (int)pid);                                     /* its own group either way */
    CHECK(flag == 1 ? se == (int)pid : se == (int)getsid(0)); /* a new session, or ours */
    ec_fd_close(out);
    EQI(ec_wait((int32_t)pid, 0), 0);
  }
  EQI(ec_getpgid(0), (int64_t)getpgid(0));
  EQI(ec_getpgid(-5), -ESRCH);
  /* the caller's own group helpers, in a forked process so ours is left alone */
  pid_t f = fork();
  if (f == 0) {
    int64_t sid = ec_setsid();
    _exit(sid == (int64_t)getpid() && ec_getpgid(0) == sid && ec_setsid() == -EPERM ? 0 : 1);
  }
  int st;
  CHECK(waitpid(f, &st, 0) == f && WIFEXITED(st) && WEXITSTATUS(st) == 0);
  f = fork();
  if (f == 0) {
    _exit(ec_setpgid(0, 0) == 0 && ec_getpgid(0) == (int64_t)getpid() ? 0 : 1);
  }
  CHECK(waitpid(f, &st, 0) == f && WIFEXITED(st) && WEXITSTATUS(st) == 0);
  unlink(log);
  unlink(inp);
  rmdir(dir);
}

static void test_sparse_and_statvfs(void) {
  char path[4200];
  path_in(path, sizeof path, "sparse.img");
  set_str(path);
  int64_t fd = ec_fd_open(1 | 4 | 16, 0600);
  CHECK(fd >= 3);
  EQI(ec_fd_truncate((int32_t)fd, 1 << 20), 0); /* a megabyte that was never written */
  EQI(ec_fd_stat((int32_t)fd), 0);
  EQI(out_u64(0), 1 << 20);
  CHECK(out_u64(32) < (uint64_t)1 << 20); /* sparse: far less than the size is allocated */
  set_data("x");
  EQI(ec_fd_pwrite((int32_t)fd, 0), 1);
  EQI(ec_fd_stat((int32_t)fd), 0);
  CHECK(out_u64(32) >= 512 && out_u64(32) % 512 == 0);
  ec_fd_close((int32_t)fd);
  unlink(path);
  /* statvfs of the temporary directory */
  set_str(tmpdir);
  EQI(ec_statvfs(), 0);
  EQI(ec_out_len(), 56);
  uint64_t fr = out_u64(0), blocks = out_u64(8), bfree = out_u64(16), bavail = out_u64(24);
  uint64_t files = out_u64(32), ffree = out_u64(40), favail = out_u64(48);
  CHECK(fr >= 512 && (fr & (fr - 1)) == 0);
  CHECK(blocks > 0 && bfree <= blocks && bavail <= bfree);
  CHECK(ffree <= files && favail <= ffree);
  set_str("/nonexistent/eider");
  EQI(ec_statvfs(), -ENOENT);
}

/* in = the strings, each followed by NUL (ec_run_ex's form), then the stdin bytes */
static void run_in(const char *const *strv, int n, const char *data, size_t dlen) {
  ec_in_clear();
  for (int i = 0; i < n; i++) {
    push_str(strv[i]);
    ec_in_push(0);
  }
  for (size_t i = 0; i < dlen; i++) ec_in_push((unsigned char)data[i]);
}

/* the captured stdout of the last ec_run_ex: n bytes equal to want */
static int run_stdout_is(const char *want, size_t n) {
  size_t len = (size_t)out_u64(0);
  if (len != n || (size_t)ec_out_len() < 8 + n) return 0;
  for (size_t i = 0; i < n; i++)
    if (ec_out_byte((int64_t)(8 + i)) != (unsigned char)want[i]) return 0;
  return 1;
}

static void test_run_ex(void) {
  /* stdin to cat, captured */
  const char *cat[] = {"cat"};
  run_in(cat, 1, "hello\nthere\0nul", 15);
  EQI(ec_run_ex(1, 0, 0, 16, 1, 0), 0);
  CHECK(run_stdout_is("hello\nthere\0nul", 15));
  /* more than a pipe holds in both directions at once: the feed and the drain must interleave */
  size_t big = 3 * 1024 * 1024;
  char *src = malloc(big);
  CHECK(src != NULL);
  for (size_t i = 0; i < big; i++) src[i] = (char)(i * 31 + 7);
  run_in(cat, 1, src, big);
  EQI(ec_run_ex(1, 0, 20000, 16, 1, 0), 0);
  CHECK(run_stdout_is(src, big));
  free(src);
  /* empty input: end of input at once, so cat ends */
  run_in(cat, 1, "", 0);
  EQI(ec_run_ex(1, 0, 5000, 16, 1, 0), 0);
  CHECK(run_stdout_is("", 0));
  /* a child that never reads its input is not an error: its status is the result */
  const char *tr[] = {"true"};
  src = malloc(big);
  CHECK(src != NULL);
  memset(src, 'x', big);
  run_in(tr, 1, src, big);
  EQI(ec_run_ex(1, 0, 20000, 16, 1, 0), 0);
  free(src);
  /* no stdin flag: the data part must be empty; with it, the child's stdin is the data */
  run_in(cat, 1, "x", 1);
  EQI(ec_run_ex(1, 0, 0, 0, 1, 0), -EINVAL);
  /* environment and directory together */
  char *real = realpath(tmpdir, NULL);
  CHECK(real != NULL);
  const char *envdir[] = {"sh", "-c", "echo $EIDER_RUN_X; pwd", "EIDER_RUN_X=seen", tmpdir};
  run_in(envdir, 5, "", 0);
  EQI(ec_run_ex(1, 0, 0, 8, 3, 1), 0);
  {
    char want[4400];
    snprintf(want, sizeof want, "seen\n%s\n", real);
    CHECK(run_stdout_is(want, strlen(want)));
  }
  free(real);
  /* the directory counted in the strings but the flag missing: more strings than promised */
  run_in(envdir, 5, "", 0);
  EQI(ec_run_ex(1, 0, 0, 0, 3, 1), -EINVAL);
  /* a deadline still applies while input is being fed */
  const char *slp[] = {"sleep", "30"};
  run_in(slp, 2, "ignored", 7);
  EQI(ec_run_ex(1, 1, 200, 16, 2, 0), 256);
  /* a failing start: the step in out; bad flags */
  const char *bad[] = {"pwd", "/nonexistent/eider"};
  run_in(bad, 2, "", 0);
  EQI(ec_run_ex(1, 0, 0, 8, 1, 0), -ENOENT);
  EQI(out_i32(0), 20);
  const char *no[] = {"no-such-program-eider"};
  run_in(no, 1, "", 0);
  EQI(ec_run_ex(1, 0, 0, 0, 1, 0), -ENOENT);
  EQI(ec_run_ex(1, 0, 0, 2, 1, 0), -EINVAL);
  EQI(ec_run_ex(2, 0, 0, 0, 1, 0), -EINVAL);
  EQI(ec_run_ex(1, 0, 0, 0, 0, 0), -EINVAL);
  CHECK(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD); /* every child was reaped */
}

static void test_tcp(void) {
  echo_round(4);
  echo_round(6);
  /* a blocking connect to a closed port is refused */
  unsigned char a[16];
  int64_t s = ec_sock_open(4, 1, 0);
  set_addr(a, addr4(a, 0, 127, 0, 0, 1));
  EQI(ec_sock_bind((int32_t)s), 0);
  EQI(ec_sock_name((int32_t)s, 0), 0);
  int port = out_port();
  ec_fd_close((int32_t)s); /* bound, never listened: the port refuses */
  s = ec_sock_open(4, 1, 0);
  set_addr(a, addr4(a, port, 127, 0, 0, 1));
  EQI(ec_sock_connect((int32_t)s), -ECONNREFUSED);
  EQI(ec_err_kind(-ECONNREFUSED), 8);
  EQI(ec_sock_name((int32_t)s, 1), -ENOTCONN);
  ec_fd_close((int32_t)s);
  /* malformed addresses and arguments */
  s = ec_sock_open(4, 1, 0);
  set_addr(a, 6);
  EQI(ec_sock_bind((int32_t)s), -EINVAL);
  ec_in_clear();
  EQI(ec_sock_connect((int32_t)s), -EINVAL);
  ec_fd_close((int32_t)s);
  EQI(ec_sock_open(5, 1, 0), -EAFNOSUPPORT);
  EQI(ec_sock_open(4, 3, 0), -EINVAL);
}

static void test_udp(void) {
  unsigned char a[16], b[16];
  int64_t s1 = ec_sock_open(4, 2, 0), s2 = ec_sock_open(4, 2, 0);
  CHECK(s1 >= 3 && s2 >= 3);
  set_addr(a, addr4(a, 0, 127, 0, 0, 1));
  EQI(ec_sock_bind((int32_t)s1), 0);
  EQI(ec_sock_bind((int32_t)s2), 0);
  EQI(ec_sock_name((int32_t)s1, 0), 0);
  size_t n1 = take(a, sizeof a);
  EQI(ec_sock_name((int32_t)s2, 0), 0);
  size_t n2 = take(b, sizeof b);
  EQI(ec_sock_setopt((int32_t)s1, 8, 1), 0);
  /* s1 -> s2, with a NUL byte in the datagram */
  ec_in_clear();
  push_bytes(b, n2);
  push_bytes("ping\0!", 6);
  EQI(ec_sock_sendto((int32_t)s1, (int32_t)n2), 6);
  EQI(ec_sock_recvfrom((int32_t)s2, 100), 6);
  EQI(ec_out_byte(0), (int64_t)n1);
  int same = 1;
  for (size_t i = 0; i < n1; i++) same = same && ec_out_byte((int64_t)(1 + i)) == a[i];
  CHECK(same); /* the sender is s1 */
  EQI(ec_out_len(), (int64_t)(1 + n1 + 6));
  EQI(ec_out_byte((int64_t)(1 + n1 + 4)), 0);
  /* reply, and a datagram longer than max is truncated */
  ec_in_clear();
  push_bytes(a, n1);
  push_str("pong-pong");
  EQI(ec_sock_sendto((int32_t)s2, (int32_t)n1), 9);
  EQI(ec_sock_recvfrom((int32_t)s1, 4), 4);
  EQI(ec_out_len(), (int64_t)(1 + n2 + 4));
  /* sendto with an address length past the input */
  set_data("x");
  EQI(ec_sock_sendto((int32_t)s1, 50), -EINVAL);
  /* connected UDP: send/recv */
  set_addr(b, n2);
  EQI(ec_sock_connect((int32_t)s1), 0);
  set_data("abc");
  EQI(ec_sock_send((int32_t)s1), 3);
  EQI(ec_sock_recv((int32_t)s2, 100, 0), 3);
  CHECK(out_is("abc"));
  ec_fd_close((int32_t)s1);
  ec_fd_close((int32_t)s2);
}

static void test_unix(void) {
  unsigned char a[200], got[200];
  char path[4200];
  path_in(path, sizeof path, "sock");
  size_t an = addr_unix(a, path);
  int64_t ls = ec_sock_open(1, 1, 0);
  CHECK(ls >= 3);
  set_addr(a, an);
  EQI(ec_sock_bind((int32_t)ls), 0);
  EQI(ec_sock_listen((int32_t)ls, 4), 0);
  EQI(ec_sock_name((int32_t)ls, 0), 0);
  size_t gn = take(got, sizeof got);
  CHECK(gn == an && !memcmp(got, a, an));
  int64_t cs = ec_sock_open(1, 1, 0);
  set_addr(a, an);
  EQI(ec_sock_connect((int32_t)cs), 0); /* the backlog takes it before accept */
  int64_t ss = ec_sock_accept((int32_t)ls, 0);
  CHECK(ss >= 3);
  EQI(ec_out_byte(0), 1); /* an unnamed peer: family only */
  EQI(ec_out_len(), 3);
  set_data("over unix");
  EQI(ec_sock_send((int32_t)cs), 9);
  EQI(ec_sock_recv((int32_t)ss, 100, 0), 9);
  CHECK(out_is("over unix"));
  EQI(ec_sock_name((int32_t)cs, 1), 0);
  gn = take(got, sizeof got);
  CHECK(gn == an && !memcmp(got, a, an));
  /* the peer is gone: send fails with EPIPE, no SIGPIPE */
  ec_fd_close((int32_t)ss);
  set_data("late");
  int64_t e = ec_sock_send((int32_t)cs);
  CHECK(e == -EPIPE || e == -ECONNRESET);
  ec_fd_close((int32_t)cs);
  ec_fd_close((int32_t)ls);
  unlink(path);
  /* a path too long for sun_path */
  char lng[300];
  memset(lng, 'x', sizeof lng - 1);
  lng[sizeof lng - 1] = 0;
  ls = ec_sock_open(1, 1, 0);
  unsigned char big[400];
  set_addr(big, addr_unix(big, lng));
  EQI(ec_sock_bind((int32_t)ls), -EINVAL);
  ec_fd_close((int32_t)ls);
  /* socketpair */
  EQI(ec_sock_pair(1), 0);
  int x = out_i32(0), y = out_i32(4);
  CHECK(x >= 3 && y >= 3 && (fcntl(x, F_GETFD) & FD_CLOEXEC));
  set_data("pair");
  EQI(ec_sock_send(x), 4);
  EQI(ec_read_fd(y, 10), 4);
  CHECK(out_is("pair"));
  ec_fd_close(x);
  ec_fd_close(y);
  EQI(ec_sock_pair(7), -EINVAL);
}

/* A lookup on a thread of its own: its answer is the one ec_dns_lookup gives, a deadline passes
   without it (flags 64: the thread holds the lookup until it is cancelled, so what the test sees
   does not depend on how the threads are scheduled, #210), and an abandoned lookup frees itself. */
static void test_dns_deadline(void) {
  ec_in_clear();
  push_str("127.0.0.1");
  ec_in_push(0);
  push_str("8080");
  int64_t j = ec_dns_start(4, 1, 2);
  CHECK(j > 0);
  int64_t fd = ec_dns_job_fd(j);
  CHECK(fd >= 0);
  EQI(ec_fd_wait((int32_t)fd, 1, 30000), 1);
  /* a timeout near INT64_MAX does not overflow the deadline (it did: signed overflow; audit R3 of #246) */
  EQI(ec_fd_wait((int32_t)fd, 1, INT64_MAX), 1);
  /* a free slot's even generation is not a handle: freeing it again would put the slot on the free list twice */
  int64_t ch = ec_atomic_new(7);
  EQI(ec_atomic_free(ch), 0);
  int64_t forged = (int64_t)((((uint64_t)ch >> 32) + 1) << 32 | ((uint64_t)ch & 0xffffffffu));
  EQI(ec_atomic_free(forged), -EINVAL);
  EQI(ec_atomic_free(ch), -EINVAL);
  /* ec_dns_finish after the byte but before the state is published (built with -DEI_CORE_TEST_HOOKS the thread waits 30 ms
     between the two): it waits for the thread, it does not return -EAGAIN (it did: "cannot resolve localhost: Resource
     temporarily unavailable" on a busy machine) */
  EQI(ec_dns_finish(j), 1);
  CHECK(ec_out_byte(0) == 1 && ec_out_byte(1) == 7 && ec_out_byte(2) == 4 && ec_out_byte(5) == 127);
  EQI(ec_out_byte(3) * 256 + ec_out_byte(4), 8080);
  EQI(ec_dns_finish(j), -EINVAL); /* the job is gone */
  /* a resolver error comes through finish, with the status ec_dns_lookup gives */
  ec_in_clear();
  push_str("not-a-number");
  j = ec_dns_start(0, 1, 2);
  CHECK(j > 0);
  EQI(ec_fd_wait((int32_t)ec_dns_job_fd(j), 1, 30000), 1);
  int64_t e = ec_dns_finish(j);
  CHECK(e <= -1000001 && e >= -1000009);
  /* a deadline passes first: nothing is readable, the job is abandoned, the thread frees it */
  for (int round = 0; round < 3; round++) {
    ec_in_clear();
    push_str("127.0.0.1");
    ec_in_push(0);
    push_str("9");
    j = ec_dns_start(4, 1, 2 | 64);
    CHECK(j > 0);
    EQI(ec_fd_wait((int32_t)ec_dns_job_fd(j), 1, 30), 0);
    EQI(ec_dns_finish(j), -EAGAIN); /* still running */
    EQI(ec_dns_cancel(j), 0);
    EQI(ec_dns_cancel(j), -EINVAL);
  }
  /* cancelling a lookup that is already done frees it at once */
  ec_in_clear();
  push_str("127.0.0.1");
  ec_in_push(0);
  push_str("9");
  j = ec_dns_start(4, 1, 2);
  EQI(ec_fd_wait((int32_t)ec_dns_job_fd(j), 1, 30000), 1);
  EQI(ec_dns_cancel(j), 0);
  /* a bad family is refused, and numbers that are no job */
  EQI(ec_dns_start(5, 0, 0), -EINVAL);
  EQI(ec_dns_job_fd(0), -EINVAL);
  EQI(ec_dns_finish(1000), -EINVAL);
  EQI(ec_dns_cancel(-3), -EINVAL);
  /* let the abandoned threads end before the leak checks of a sanitizer */
  struct timespec ts = {0, 500 * 1000000L};
  nanosleep(&ts, NULL);
}

static void test_dns(void) {
  /* localhost: every result is a loopback address with the asked-for port */
  ec_in_clear();
  push_str("localhost");
  ec_in_push(0);
  push_str("80");
  int64_t n = ec_dns_lookup(0, 1, 0);
  CHECK(n >= 1);
  int64_t at = 0, len = ec_out_len();
  int ok = 1, seen = 0;
  while (at < len) {
    int st = ec_out_byte(at), an = ec_out_byte(at + 1);
    int64_t ad = at + 2;
    int fam = ec_out_byte(ad), port = ec_out_byte(ad + 1) * 256 + ec_out_byte(ad + 2);
    if (st != 1 || port != 80) ok = 0;
    if (fam == 4 && (an != 7 || ec_out_byte(ad + 3) != 127)) ok = 0;
    if (fam == 6 && (an != 23 || ec_out_byte(ad + 18) != 1)) ok = 0;
    if (fam != 4 && fam != 6) ok = 0;
    at = ad + an;
    seen++;
  }
  CHECK(ok && at == len && seen == n);
  /* numeric lookups, by family */
  ec_in_clear();
  push_str("127.0.0.1");
  ec_in_push(0);
  push_str("8080");
  EQI(ec_dns_lookup(4, 2, 2), 1);
  EQI(ec_out_len(), 9);
  CHECK(ec_out_byte(0) == 2 && ec_out_byte(1) == 7 && ec_out_byte(2) == 4 && ec_out_byte(5) == 127);
  EQI(ec_out_byte(3) * 256 + ec_out_byte(4), 8080);
  ec_in_clear();
  push_str("::1");
  EQI(ec_dns_lookup(6, 1, 2), 1);
  CHECK(ec_out_byte(2) == 6 && ec_out_byte(20) == 1);
  /* a name with the numeric-only flag: a resolver error, with a message (no network used) */
  ec_in_clear();
  push_str("not-a-number");
  int64_t e = ec_dns_lookup(0, 1, 2);
  CHECK(e <= -1000001 && e >= -1000009);
  EQI(ec_err_kind(e), 4);
  EQI(ec_err_kind(-1000002), 17);
  EQI(ec_err_kind(-1000005), 18);
  EQI(ec_err_kind(0), 0);
  EQI(ec_err_kind(5), 0);
  EQI(ec_err_kind(-EBADF), 0);
  EQI(ec_err_kind(-ENOENT), 4);
  EQI(ec_err_kind(-EPIPE), 6);
  ec_errstr(e);
  CHECK(ec_out_len() > 0 && !out_is("unknown error"));
  /* passive with no host: the wildcard address */
  ec_in_clear();
  ec_in_push(0);
  push_str("9");
  EQI(ec_dns_lookup(4, 1, 1), 1);
  CHECK(ec_out_byte(5) == 0 && ec_out_byte(8) == 0);
  EQI(ec_dns_lookup(5, 0, 0), -EINVAL);
  /* reverse, numerically */
  unsigned char a[16];
  set_addr(a, addr4(a, 80, 127, 0, 0, 1));
  EQI(ec_dns_reverse(1 | 2), 0);
  unsigned char b[64];
  size_t bn = take(b, sizeof b);
  CHECK(bn == 12 && !memcmp(b, "127.0.0.1\0" "80", 12));
  ec_in_clear();
  EQI(ec_dns_reverse(1), -EINVAL);
}

static int wake_fd;
static void *waker_thread(void *p) {
  (void)p;
  ec_sleep_ns(20 * 1000000);
  ec_waker_wake(wake_fd);
  return NULL;
}

static void test_waker(void) {
  int64_t p = ec_poll_new();
  EQI(ec_waker_new(), 0);
  int r = out_i32(0), w = out_i32(4);
  CHECK(r >= 3 && w >= 3);
  EQI(ec_poll_ctl((int32_t)p, 0, r, 1, 7), 0);
  Event ev[4];
  EQI(wait_events((int)p, ev, 4, 0), 0);
  wake_fd = w;
  pthread_t t;
  pthread_create(&t, NULL, waker_thread, NULL);
  int n = wait_events((int)p, ev, 4, 5000);
  pthread_join(t, NULL);
  CHECK(n == 1 && ev[0].token == 7 && (ev[0].flags & 1));
  /* several wakes before a drain are one readiness; draining clears it */
  EQI(ec_waker_wake(w), 0);
  EQI(ec_waker_wake(w), 0);
  CHECK(ec_read_fd(r, 4096) > 0);
  int64_t again = ec_read_fd(r, 4096);
  CHECK(again == -EAGAIN || again == -EWOULDBLOCK);
  EQI(wait_events((int)p, ev, 4, 0), 0);
  /* one-shot: one event, then nothing until re-armed */
  EQI(ec_poll_ctl((int32_t)p, 1, r, 1 | 8, 8), 0);
  ec_waker_wake(w);
  EQI(wait_events((int)p, ev, 4, 1000), 1);
  EQI(ev[0].token, 8);
  EQI(wait_events((int)p, ev, 4, 0), 0);
  EQI(ec_poll_ctl((int32_t)p, 1, r, 1, 9), 0);
  EQI(wait_events((int)p, ev, 4, 1000), 1);
  EQI(ev[0].token, 9);
  ec_read_fd(r, 4096);
  /* timeouts: the wait lasts about as long as asked */
  int64_t t0 = ec_time_mono_ns();
  EQI(wait_events((int)p, ev, 4, 50), 0);
  int64_t dt = ec_time_mono_ns() - t0;
  CHECK(dt >= 45 * 1000000 && dt < 2000 * (int64_t)1000000);
  EQI(ec_poll_ctl((int32_t)p, 3, r, 1, 0), -EINVAL);
  EQI(ec_poll_ctl((int32_t)p, 2, r, 0, 0), 0);
  ec_fd_close(r);
  if (w != r) ec_fd_close(w);
  ec_fd_close((int32_t)p);
}

// ---- time

static void on_alarm(int s) { (void)s; }

static void test_time(void) {
  int64_t prev = ec_time_mono_ns();
  int mono = 1;
  for (int i = 0; i < 10000; i++) {
    int64_t t = ec_time_mono_ns();
    if (t < prev) mono = 0;
    prev = t;
  }
  CHECK(mono);
  CHECK(ec_time_wall_ns() > (int64_t)1577836800 * 1000000000); /* after 2020-01-01 */
  int64_t t0 = ec_time_mono_ns();
  EQI(ec_sleep_ns(30 * 1000000), 0);
  int64_t dt = ec_time_mono_ns() - t0;
  CHECK(dt >= 30 * 1000000 && dt < 2000 * (int64_t)1000000);
  EQI(ec_sleep_ns(0), 0);
  EQI(ec_sleep_ns(-5), 0);
  /* a 1 ms interval timer interrupts the sleep constantly: it still lasts the full time */
  struct sigaction sa;
  memset(&sa, 0, sizeof sa);
  sa.sa_handler = on_alarm;
  sigemptyset(&sa.sa_mask);
  sigaction(SIGALRM, &sa, NULL);
  struct itimerval it = {{0, 1000}, {0, 1000}}, off = {{0, 0}, {0, 0}};
  setitimer(ITIMER_REAL, &it, NULL);
  t0 = ec_time_mono_ns();
  EQI(ec_sleep_ns(50 * 1000000), 0);
  dt = ec_time_mono_ns() - t0;
  setitimer(ITIMER_REAL, &off, NULL);
  signal(SIGALRM, SIG_DFL);
  CHECK(dt >= 50 * 1000000);
}

// ---- randomness

static void test_random(void) {
  unsigned char a[64], b[64];
  EQI(ec_random(64, 0), 64);
  EQI(ec_out_len(), 64);
  take(a, sizeof a + 0);
  EQI(ec_random(64, 1), 64);
  take(b, sizeof b);
  CHECK(memcmp(a, b, 63) != 0);
  int distinct = 0;
  for (int i = 1; i < 63; i++) distinct += a[i] != a[0];
  CHECK(distinct > 0);
  EQI(ec_random(0, 0), 0);
  EQI(ec_out_len(), 0);
  EQI(ec_random(-1, 0), -EINVAL);
  EQI(ec_random((int64_t)1 << 40, 0), -EINVAL);
  EQI(ec_random((int64_t)1 << 20, 0), (int64_t)1 << 20); /* the largest request */
}

// ---- signals

static int sig_read(int fd, int64_t p, int want) {
  Event ev[4];
  for (int tries = 0; tries < 50; tries++) {
    int64_t k = ec_read_fd(fd, 64);
    if (k > 0) {
      for (int64_t i = 0; i < k; i++)
        if (ec_out_byte(i) == want) return 1;
      continue;
    }
    wait_events((int)p, ev, 4, 100);
  }
  return 0;
}

static void test_signals(void) {
  { /* no descriptor for the pipe now is not for ever (#303) */
    struct rlimit old, none;
    EQI(getrlimit(RLIMIT_NOFILE, &old), 0);
    none = old;
    none.rlim_cur = 3;
    EQI(setrlimit(RLIMIT_NOFILE, &none), 0);
    EQI(ec_signal_fd(), -EMFILE);
    EQI(setrlimit(RLIMIT_NOFILE, &old), 0);
  }
  int64_t sfd = ec_signal_fd();
  CHECK(sfd >= 3);
  EQI(ec_signal_fd(), sfd); /* the same pipe every time */
  CHECK(fcntl((int)sfd, F_GETFL) & O_NONBLOCK);
  int64_t p = ec_poll_new();
  EQI(ec_poll_ctl((int32_t)p, 0, (int32_t)sfd, 1, 42), 0);
  const int sigs[] = {15, 2, 1};
  for (int i = 0; i < 3; i++) {
    EQI(ec_signal_set(sigs[i], 2), 0);
    EQI(ec_kill((int32_t)ec_getpid(), sigs[i]), 0);
    Event ev[4];
    int n = wait_events((int)p, ev, 4, 2000);
    CHECK(n == 1 && ev[0].token == 42);
    check(sig_read((int)sfd, p, sigs[i]), "signal delivered as an event", __LINE__);
    EQI(ec_signal_set(sigs[i], 0), 0);
  }
  /* SIGCHLD when a child exits */
  EQI(ec_signal_set(17, 2), 0);
  set_child("exit3");
  int64_t pid = ec_spawn(0, 1, 1);
  CHECK(pid > 0);
  check(sig_read((int)sfd, p, 17), "SIGCHLD delivered as an event", __LINE__);
  EQI(ec_wait((int32_t)pid, 0), 3);
  EQI(out_i32(0), pid);
  /* the child does not inherit our handlers, our mask or an ignored SIGPIPE */
  EQI(ec_signal_set(15, 2), 0);
  EQI(ec_signal_mask(10, 1), 0);
  set_child("sigstate");
  pid = ec_spawn(1, 2, 0);
  CHECK(pid > 0);
  int out = out_i32(4);
  EQI(ec_read_fd(out, 64), 5);
  CHECK(out_is("clean"));
  ec_fd_close(out);
  EQI(ec_wait((int32_t)pid, 0), 0);
  EQI(ec_signal_set(15, 0), 0);
  EQI(ec_signal_set(17, 0), 0);
  while (ec_read_fd((int)sfd, 64) > 0) {}
  /* a blocked signal waits until it is unblocked */
  EQI(ec_signal_set(10, 2), 0);
  pthread_kill(pthread_self(), SIGUSR1);
  EQI(ec_read_fd((int)sfd, 64), -EAGAIN);
  EQI(ec_signal_mask(10, 0), 0);
  check(sig_read((int)sfd, p, 10), "unblocked signal delivered", __LINE__);
  EQI(ec_signal_set(10, 0), 0);
  /* ignore, and bad numbers */
  EQI(ec_signal_set(12, 1), 0);
  EQI(ec_kill((int32_t)ec_getpid(), 12), 0);
  EQI(ec_signal_set(12, 0), 0);
  EQI(ec_signal_set(9, 2), -EINVAL);
  EQI(ec_signal_set(99, 0), -EINVAL);
  EQI(ec_signal_set(15, 3), -EINVAL);
  EQI(ec_signal_mask(0, 1), -EINVAL);
  EQI(ec_kill((int32_t)ec_getpid(), 0), 0);
  EQI(ec_kill((int32_t)ec_getpid(), 77), -EINVAL);
  ec_fd_close((int32_t)p);
}

// ---- processes

static void test_spawn(void) {
  /* all three piped: write stdin, read stdout to the end, then stderr */
  set_child("echo");
  int64_t pid = ec_spawn(2, 2, 2);
  CHECK(pid > 0);
  EQI(ec_out_len(), 12);
  int in = out_i32(0), out = out_i32(4), err = out_i32(8);
  CHECK(in >= 3 && out >= 3 && err >= 3);
  CHECK((fcntl(in, F_GETFD) & FD_CLOEXEC) && (fcntl(out, F_GETFD) & FD_CLOEXEC));
  set_data("ping\npong\n");
  EQI(ec_fd_write(in), 10);
  ec_fd_close(in);
  char all[64] = {0};
  size_t at = 0;
  for (;;) {
    int64_t k = ec_read_fd(out, 64);
    if (k <= 0) break;
    for (int64_t i = 0; i < k && at < sizeof all - 1; i++) all[at++] = (char)ec_out_byte(i);
  }
  CHECK(!strcmp(all, "ping\npong\n"));
  EQI(ec_read_fd(err, 64), 4);
  CHECK(out_is("done"));
  ec_fd_close(out);
  ec_fd_close(err);
  EQI(ec_wait((int32_t)pid, 0), 0);
  /* stdin from /dev/null, stdout piped, stderr inherited */
  set_child("echo");
  pid = ec_spawn(1, 2, 1);
  CHECK(pid > 0);
  CHECK(out_i32(0) == -1 && out_i32(8) == -1);
  out = out_i32(4);
  EQI(ec_read_fd(out, 64), 0); /* /dev/null is empty */
  ec_fd_close(out);
  EQI(ec_wait((int32_t)pid, 0), 0);
  /* non-blocking wait, kill, and the signal in the result */
  set_child("sleep");
  pid = ec_spawn(1, 1, 1);
  CHECK(pid > 0);
  EQI(ec_wait((int32_t)pid, 1), -EAGAIN);
  EQI(ec_kill((int32_t)pid, 0), 0);
  EQI(ec_kill((int32_t)pid, 15), 0);
  EQI(ec_wait((int32_t)pid, 0), 256 + 15);
  EQI(ec_wait((int32_t)pid, 1), -ECHILD);
  /* exec failure is the spawn's result; nothing is left to reap */
  ec_in_clear();
  push_str("/nonexistent/eider-no-such-program");
  EQI(ec_spawn(0, 2, 2), -ENOENT);
  EQI(ec_out_len(), 0);
  ec_in_clear();
  push_str("eider-no-such-program-on-path");
  EQI(ec_spawn(2, 0, 0), -ENOENT);
  EQI(ec_wait(-1, 1), -ECHILD);
  set_child("echo");
  EQI(ec_spawn(3, 0, 0), -EINVAL);
  ec_in_clear();
  EQI(ec_spawn(0, 0, 0), -EINVAL);
  CHECK(ec_getpid() == (int64_t)getpid());
}

// ---- one descriptor's readiness

static int late_fd;
static void *late_writer(void *p) {
  (void)p;
  ec_sleep_ns(30 * 1000000);
  set_data("x");
  ec_fd_write(late_fd);
  return NULL;
}

static void test_fd_wait(void) {
  EQI(ec_pipe(), 0);
  int r = out_i32(0), w = out_i32(4);
  EQI(ec_fd_wait(r, 1, 0), 0);  /* nothing to read yet */
  EQI(ec_fd_wait(w, 2, 0), 2);  /* an empty pipe is writable */
  EQI(ec_fd_wait(w, 3, 0), 2);
  int64_t t0 = ec_time_mono_ns();
  EQI(ec_fd_wait(r, 1, 50), 0); /* the time runs out */
  int64_t dt = ec_time_mono_ns() - t0;
  CHECK(dt >= 49 * 1000000 && dt < 2000 * (int64_t)1000000);
  late_fd = w;
  pthread_t t;
  pthread_create(&t, NULL, late_writer, NULL);
  t0 = ec_time_mono_ns();
  EQI(ec_fd_wait(r, 1, -1), 1); /* forever: until the write */
  dt = ec_time_mono_ns() - t0;
  pthread_join(t, NULL);
  CHECK(dt >= 20 * 1000000);
  EQI(ec_read_fd(r, 16), 1);
  ec_fd_close(w);
  CHECK(ec_fd_wait(r, 1, 1000) & 8); /* the writer has gone: hang-up */
  EQI(ec_fd_wait(r, 0, 0), -EINVAL);
  EQI(ec_fd_wait(r, 4, 0), -EINVAL);
  ec_fd_close(r);
  EQI(ec_fd_wait(r, 1, 0), -EBADF);
  /* two descriptors: the first's flags in bits 0-3, the second's in 4-7 */
  EQI(ec_pipe(), 0);
  int r1 = out_i32(0), w1 = out_i32(4);
  EQI(ec_pipe(), 0);
  int r2 = out_i32(0), w2 = out_i32(4);
  EQI(ec_fd_wait2(r1, 1, r2, 1, 0), 0);
  EQI(ec_fd_wait2(w1, 2, r2, 1, 0), 2); /* the first is writable */
  EQI(ec_fd_wait2(r1, 1, w2, 2, 0), 2 << 4);
  EQI(ec_fd_wait2(w1, 2, w2, 2, 0), 2 | (2 << 4));
  CHECK(ec_fd_wait2(r1, 1, r2, 1, 30) == 0);
  late_fd = w2;
  pthread_t t2;
  pthread_create(&t2, NULL, late_writer, NULL);
  EQI(ec_fd_wait2(r1, 1, r2, 1, -1), 1 << 4); /* the second becomes readable */
  pthread_join(t2, NULL);
  EQI(ec_fd_wait2(r1, 0, r2, 1, 0), -EINVAL);
  EQI(ec_fd_wait2(r1, 1, r2, 4, 0), -EINVAL);
  ec_fd_close(r1);
  ec_fd_close(w1);
  ec_fd_close(r2);
  ec_fd_close(w2);
  EQI(ec_fd_wait2(r1, 1, r2, 1, 0), -EBADF);
}

// ---- atomic cells

static int64_t shared_cell;

static void *cell_adder(void *p) {
  int32_t order = *(int32_t *)p;
  for (int i = 0; i < 20000; i++) ec_atomic_add(shared_cell, 1, order);
  return NULL;
}

static void *cell_casser(void *p) {
  (void)p;
  for (int i = 0; i < 20000; i++) {
    int64_t seen = ec_atomic_load(shared_cell, 0);
    for (;;) {
      int64_t got = ec_atomic_cas(shared_cell, seen, seen + 1, 3);
      if (got == seen) break;
      seen = got;
    }
  }
  return NULL;
}

/* cells made and freed from many threads at once: every handle is distinct while in use */
static void *cell_churn(void *p) {
  (void)p;
  int64_t mine[64];
  int ok = 1;
  for (int round = 0; round < 200; round++) {
    for (int i = 0; i < 64; i++) mine[i] = ec_atomic_new(round * 64 + i);
    for (int i = 0; i < 64; i++) ok &= ec_atomic_load(mine[i], 1) == round * 64 + i;
    for (int i = 0; i < 64; i++) ok &= ec_atomic_free(mine[i]) == 0;
  }
  return ok ? (void *)1 : NULL;
}

static void test_atomic_cells(void) {
  int64_t a = ec_atomic_new(5), b = ec_atomic_new(-1);
  CHECK(a > 0 && b > 0 && a != b);
  EQI(ec_atomic_load(a, 4), 5);
  EQI(ec_atomic_load(b, 0), -1);
  EQI(ec_atomic_store(a, 7, 2), 0);
  EQI(ec_atomic_load(a, 1), 7);
  EQI(ec_atomic_swap(a, 9, 3), 7);
  EQI(ec_atomic_add(a, -10, 4), 9);
  EQI(ec_atomic_load(a, 4), -1);
  EQI(ec_atomic_cas(a, -1, 3, 4), -1);
  EQI(ec_atomic_cas(a, -1, 4, 1), 3); /* failed: what was there */
  EQI(ec_atomic_load(a, 99), 3);      /* an unknown ordering is sequentially consistent */
  EQI(ec_atomic_store(a, INT64_MAX, 1), 0);
  EQI(ec_atomic_add(a, 1, 0), INT64_MAX); /* wraps */
  EQI(ec_atomic_load(a, 4), INT64_MIN);
  EQI(ec_atomic_load(b, 0), -1); /* the other cell is untouched */
  EQI(ec_atomic_free(a), 0);
  EQI(ec_atomic_free(a), -EINVAL); /* twice */
  EQI(ec_atomic_free(0), -EINVAL);
  EQI(ec_atomic_free(-5), -EINVAL);
  EQI(ec_atomic_free((int64_t)1 << 40 | 3), -EINVAL);
  int64_t c = ec_atomic_new(0);
  CHECK(c != a && (c & 0xffffffff) == (a & 0xffffffff)); /* the slot is reused, the handle isn't */
  EQI(ec_atomic_free(c), 0);
  EQI(ec_atomic_free(b), 0);
  for (int32_t order = 0; order <= 4; order++) {
    shared_cell = ec_atomic_new(0);
    int32_t ords[8];
    pthread_t th[8];
    for (int i = 0; i < 8; i++) {
      ords[i] = order;
      pthread_create(&th[i], NULL, i % 2 ? cell_adder : cell_casser, &ords[i]);
    }
    for (int i = 0; i < 8; i++) pthread_join(th[i], NULL);
    EQI(ec_atomic_load(shared_cell, 4), 8 * 20000);
    EQI(ec_atomic_free(shared_cell), 0);
  }
  pthread_t th[8];
  for (int i = 0; i < 8; i++) pthread_create(&th[i], NULL, cell_churn, NULL);
  int all = 1;
  for (int i = 0; i < 8; i++) {
    void *ok = NULL;
    pthread_join(th[i], &ok);
    all &= ok != NULL;
  }
  CHECK(all);
  /* a freed handle ends the process with a runtime error (exit 101), after flushing stdout */
  set_child("badcell");
  int64_t pid = ec_spawn(1, 2, 2);
  CHECK(pid > 0);
  int out = out_i32(4), err = out_i32(8);
  EQI(ec_read_fd(out, 64), 6);
  CHECK(out_is("before"));
  char msg[256] = {0};
  size_t at = 0;
  for (;;) {
    int64_t k = ec_read_fd(err, 64);
    if (k <= 0) break;
    for (int64_t i = 0; i < k && at < sizeof msg - 1; i++) msg[at++] = (char)ec_out_byte(i);
  }
  CHECK(!strcmp(msg, "eider: runtime error: invalid atomic handle (freed, or not made by atomic.new)\n"));
  ec_fd_close(out);
  ec_fd_close(err);
  EQI(ec_wait((int32_t)pid, 0), 101);
}

int main(int argc, char **argv) {
  if (argc >= 3 && !strcmp(argv[1], "child")) return child(argv[2]);
  snprintf(self, sizeof self, "%s", argv[0]);
  if (!strchr(self, '/')) {
    fprintf(stderr, "os_test: run with a path (it re-executes itself)\n");
    return 2;
  }
  const char *base = getenv("TMPDIR");
  snprintf(tmpdir, sizeof tmpdir, "%s/eider-os-test-XXXXXX", base && *base ? base : "/tmp");
  if (!mkdtemp(tmpdir)) {
    perror("mkdtemp");
    return 2;
  }
  umask(022);
  test_fd();
  test_chmod_and_write_mode();
  test_sparse_and_statvfs();
  test_spawn_ex();
  test_run_ex();
  test_tcp();
  test_udp();
  test_unix();
  test_dns();
  test_dns_deadline();
  test_waker();
  test_time();
  test_random();
  test_signals();
  test_spawn();
  test_fd_wait();
  test_atomic_cells();
  rmdir(tmpdir);
  printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
