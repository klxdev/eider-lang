// Tests for the Linux system-setup primitives in core/eider_core.c (contract: core/ABI.md
// "Namespaces", "TUN/TAP", "Netlink"): argument checks everywhere, and on Linux a netlink
// exchange, ec_spawn_ns into a new user and network namespace, a netlink socket and a socket
// made in another network namespace, ec_unshare and ec_setns in a forked (one-thread) child.
// The parts that need user namespaces are skipped where the system refuses them (the last line
// says how many checks ran). Built and run like os_test.c:
//   cc -std=c11 -pedantic -Wall -Wextra -Wconversion -Wshadow -Werror -o ns_test tests/core/ns_test.c core/eider_core.c -pthread
#if defined(__linux__)
#define _GNU_SOURCE 1
#elif defined(__APPLE__)
#define _DARWIN_C_SOURCE 1
#elif !defined(__FreeBSD__) && !defined(__OpenBSD__) && !defined(__NetBSD__) && !defined(__DragonFly__)
#define _POSIX_C_SOURCE 200809L
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

void ec_in_clear(void);
void ec_in_push(int32_t b);
int64_t ec_out_len(void);
int32_t ec_out_byte(int64_t i);
int64_t ec_read_fd(int32_t fd, int64_t max);
int64_t ec_fd_close(int32_t fd);
int64_t ec_fd_open(int32_t flags, int32_t mode);
int64_t ec_sock_send(int32_t fd);
int64_t ec_sock_recv(int32_t fd, int64_t max, int32_t peek);
int64_t ec_sock_bind(int32_t fd);
int64_t ec_wait(int32_t pid, int32_t nohang);
int64_t ec_spawn_ex(int32_t in_spec, int32_t out_spec, int32_t err_spec, int32_t flags, int32_t argc, int32_t envc);
int64_t ec_spawn_ns(int32_t in_spec, int32_t out_spec, int32_t err_spec, int32_t flags, int32_t argc, int32_t envc, int32_t ns);
int64_t ec_unshare(int32_t kinds);
int64_t ec_setns(int32_t fd, int32_t kind);
int64_t ec_netlink_open(int32_t protocol, int32_t nsfd);
int64_t ec_sock_open_in(int32_t nsfd, int32_t family, int32_t type, int32_t nonblock);
int64_t ec_tun_open(int32_t flags, int32_t nsfd);
int64_t ec_tun_persist(int32_t fd, int32_t on);

static int failures, checks;

static void check(int ok, const char *what, int line) {
  checks++;
  if (!ok) {
    failures++;
    fprintf(stderr, "FAIL ns_test.c:%d: %s\n", line, what);
  }
}

#define CHECK(c) check((c) ? 1 : 0, #c, __LINE__)
#define EQI(e, want) check((int64_t)(e) == (int64_t)(want), #e " == " #want, __LINE__)

static void push_bytes(const void *p, size_t n) {
  const unsigned char *b = p;
  for (size_t i = 0; i < n; i++) ec_in_push(b[i]);
}

/* in = the strings, NUL-separated */
static void set_strings(const char *const *s, int n) {
  ec_in_clear();
  for (int i = 0; i < n; i++) {
    if (i) ec_in_push(0);
    push_bytes(s[i], strlen(s[i]));
  }
}

static size_t take(unsigned char *buf, size_t cap) {
  size_t n = (size_t)ec_out_len();
  if (n >= cap) n = cap - 1;
  for (size_t i = 0; i < n; i++) buf[i] = (unsigned char)ec_out_byte((int64_t)i);
  buf[n] = 0;
  return n;
}

static uint32_t out_u32(size_t at) {
  uint32_t v = 0;
  for (int i = 3; i >= 0; i--) v = v << 8 | (uint32_t)ec_out_byte((int64_t)at + i);
  return v;
}

static uint32_t le32(const unsigned char *b) {
  return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static void test_arguments(void) {
  EQI(ec_unshare(0), -EINVAL);
  EQI(ec_unshare(-1), -EINVAL);
  EQI(ec_unshare(128), -EINVAL);
  EQI(ec_setns(-1, 2), -EINVAL);
  EQI(ec_setns(0, 3), -EINVAL); /* one kind, or 0 */
  EQI(ec_setns(0, 128), -EINVAL);
  EQI(ec_netlink_open(-1, -1), -EINVAL);
  EQI(ec_netlink_open(32, -1), -EINVAL);
  EQI(ec_sock_open_in(-1, 4, 2, 0), -EBADF);
  EQI(ec_tun_open(-1, -1), -EINVAL);
  EQI(ec_tun_open(64, -1), -EINVAL);
  const char *argv[] = {"true"};
  set_strings(argv, 1);
  EQI(ec_spawn_ns(0, 0, 0, 0, 1, 0, -1), -EINVAL);
  set_strings(argv, 1);
  EQI(ec_spawn_ns(0, 0, 0, 0, 1, 0, 512), -EINVAL);
  set_strings(argv, 1);
  EQI(ec_spawn_ns(0, 0, 0, 0, 1, 0, 256 | 2), -EINVAL); /* user 0 needs a user namespace */
  set_strings(argv, 1);
  EQI(ec_spawn_ex(0, 0, 0, 32, 1, 0), -EINVAL); /* no namespaces through ec_spawn_ex's flags */
  /* ns 0 is ec_spawn_ex */
  set_strings(argv, 1);
  int64_t pid = ec_spawn_ns(0, 0, 0, 0, 1, 0, 0);
  CHECK(pid > 0);
  if (pid > 0) EQI(ec_wait((int32_t)pid, 0), 0);
}

#if defined(__linux__)
/* An RTM_GETLINK dump: the names of the links in `names` (space-separated); the link count, or
   -1 when the exchange went wrong. */
static int list_links(int32_t nl, char *names, size_t cap) {
  static const unsigned char req[32] = {32, 0, 0, 0, 18, 0, 1, 3, 9, 0, 0, 0};
  ec_in_clear();
  push_bytes(req, sizeof req);
  if (ec_sock_send(nl) != (int64_t)sizeof req) return -1;
  int count = 0;
  names[0] = 0;
  static unsigned char buf[262144];
  for (;;) {
    int64_t n = ec_sock_recv(nl, (int64_t)sizeof buf - 1, 0);
    if (n < 16) return -1;
    size_t len = take(buf, sizeof buf), at = 0;
    while (at + 16 <= len) {
      uint32_t mlen = le32(buf + at);
      unsigned type = (unsigned)buf[at + 4] | (unsigned)buf[at + 5] << 8;
      if (mlen < 16 || mlen > len - at) return -1;
      if (type == 3) return count; /* NLMSG_DONE */
      if (type == 2) return -1;    /* NLMSG_ERROR */
      if (type == 16) {            /* RTM_NEWLINK: ifinfomsg (16), then attributes */
        count++;
        size_t a = at + 32;
        while (a + 4 <= at + mlen) {
          size_t alen = (size_t)buf[a] | (size_t)buf[a + 1] << 8;
          unsigned atype = (unsigned)buf[a + 2] | (unsigned)buf[a + 3] << 8;
          if (alen < 4 || alen > at + mlen - a) return -1;
          if (atype == 3 && strlen(names) + alen < cap) { /* IFLA_IFNAME */
            if (names[0]) strcat(names, " ");
            strncat(names, (const char *)buf + a + 4, alen - 4);
          }
          a += (alen + 3) & ~(size_t)3;
        }
      }
      at += (mlen + 3) & ~(size_t)3;
    }
  }
}

static void test_netlink(void) {
  int64_t nl = ec_netlink_open(0, -1);
  CHECK(nl > 2);
  if (nl < 0) return;
  CHECK(fcntl((int)nl, F_GETFD) & FD_CLOEXEC);
  char names[1024];
  int n = list_links((int32_t)nl, names, sizeof names);
  CHECK(n >= 1);
  CHECK(strstr(names, "lo") != NULL);
  /* twice on one socket */
  EQI(list_links((int32_t)nl, names, sizeof names), n);
  EQI(ec_fd_close((int32_t)nl), 0);
  /* not a namespace descriptor: the thread's setns fails, nothing is left open */
  int64_t nul = open("/dev/null", O_RDONLY);
  CHECK(nul >= 0);
  CHECK(ec_netlink_open(0, (int32_t)nul) < 0);
  CHECK(ec_sock_open_in((int32_t)nul, 4, 2, 0) < 0);
  ec_in_clear();
  CHECK(ec_tun_open(1, (int32_t)nul) < 0);
  close((int)nul);
  EQI(ec_netlink_open(0, 9999), -EBADF);
  /* names: one string, shorter than IFNAMSIZ */
  ec_in_clear();
  push_bytes("a-name-of-16-byt", 16);
  EQI(ec_tun_open(1, -1), -EINVAL);
  ec_in_clear();
  push_bytes("a\0b", 3);
  EQI(ec_tun_open(1, -1), -EINVAL);
  CHECK(ec_tun_persist(-1, 1) < 0);
}

/* In a forked child (one thread, so a user namespace can be entered): unshare into a new user
   and network namespace, see only its links, reach the first namespace again through a
   descriptor (a netlink socket and a UDP socket made in it), and go back with setns. Exit code 0
   when all is as it should be, 77 when the system refuses user namespaces, else the failed step. */
static int in_child(void) {
  char before[1024], names[1024];
  int64_t home = open("/proc/self/ns/net", O_RDONLY | O_CLOEXEC);
  if (home < 0) return 2;
  int64_t nl0 = ec_netlink_open(0, -1);
  if (nl0 < 0 || list_links((int32_t)nl0, before, sizeof before) < 1) return 3;
  unsigned uid = (unsigned)geteuid(), gid = (unsigned)getegid();
  if (ec_unshare(1 | 2) < 0) return 77;
  char map[64];
  int fd = open("/proc/self/setgroups", O_WRONLY);
  if (fd >= 0) {
    if (write(fd, "deny", 4) != 4) return 77;
    close(fd);
  }
  snprintf(map, sizeof map, "0 %u 1", uid);
  fd = open("/proc/self/uid_map", O_WRONLY);
  if (fd < 0 || write(fd, map, strlen(map)) != (ssize_t)strlen(map)) return 77;
  close(fd);
  snprintf(map, sizeof map, "0 %u 1", gid);
  fd = open("/proc/self/gid_map", O_WRONLY);
  if (fd < 0 || write(fd, map, strlen(map)) != (ssize_t)strlen(map)) return 77;
  close(fd);
  /* the new namespace */
  int64_t nl1 = ec_netlink_open(0, -1);
  if (nl1 < 0) return 4;
  int n1 = list_links((int32_t)nl1, names, sizeof names);
  if (n1 < 1 || strncmp(names, "lo", 2) != 0) return 5;
  /* a namespace we own, by descriptor, from a thread of the core's: this thread stays where it is */
  int64_t mine = open("/proc/self/ns/net", O_RDONLY | O_CLOEXEC);
  if (mine < 0) return 6;
  int64_t nl2 = ec_netlink_open(0, (int32_t)mine);
  if (nl2 < 0) return 7;
  if (list_links((int32_t)nl2, names, sizeof names) != n1) return 8;
  int64_t s = ec_sock_open_in((int32_t)mine, 4, 2, 0);
  if (s < 0 || !(fcntl((int)s, F_GETFD) & FD_CLOEXEC)) return 9;
  /* the first namespace belongs to another user namespace: entering it is refused, and the
     refusal comes back from the thread */
  if (getuid() == 0 && uid != 0 && ec_netlink_open(0, (int32_t)home) != -EPERM) return 10;
  /* a second namespace of our own, and back with setns */
  if (ec_unshare(2) < 0) return 11;
  if (ec_setns((int32_t)mine, 16) != -EINVAL) return 12; /* not a UTS namespace */
  if (ec_setns((int32_t)mine, 2) < 0) return 13;
  if (ec_setns((int32_t)mine, 0) < 0) return 14;
  /* the socket opened before the unshare still talks about the first namespace */
  if (list_links((int32_t)nl0, names, sizeof names) < 1 || strcmp(names, before) != 0) return 15;
  /* the tun device: created in our namespace when the system has one */
  ec_in_clear();
  push_bytes("nstest%d", 8);
  int64_t t = ec_tun_open(1 | 2, -1);
  if (t >= 0) {
    unsigned char name[32];
    take(name, sizeof name);
    if (strcmp((const char *)name, "nstest0") != 0) return 16;
    if (list_links((int32_t)nl1, names, sizeof names) != n1 + 1 || !strstr(names, "nstest0")) return 17;
    if (ec_tun_persist((int32_t)t, 1) < 0 || ec_tun_persist((int32_t)t, 0) < 0) return 18;
    ec_fd_close((int32_t)t);
    if (list_links((int32_t)nl1, names, sizeof names) != n1) return 19;
    ec_in_clear();
    push_bytes("nsfar0", 6);
    t = ec_tun_open(2 | 8, (int32_t)mine); /* a persistent tun, through the thread */
    if (t < 0) return 20;
    ec_fd_close((int32_t)t);
    if (list_links((int32_t)nl1, names, sizeof names) != n1 + 1 || !strstr(names, "nsfar0")) return 21;
  } else if (t != -ENOENT && t != -EPERM && t != -EACCES && t != -ENODEV) {
    return 22;
  }
  return 0;
}

static int user_namespaces = 1;

static void test_unshare_setns(void) {
  fflush(stdout);
  fflush(stderr);
  pid_t pid = fork();
  if (pid == 0) _exit(in_child());
  int st = 0;
  CHECK(pid > 0 && waitpid(pid, &st, 0) == pid);
  if (WIFEXITED(st) && WEXITSTATUS(st) == 77) {
    user_namespaces = 0;
    return;
  }
  EQI(WIFEXITED(st) ? WEXITSTATUS(st) : -1, 0);
}

/* ec_spawn_ns: the child is user 0 (or keeps its id) in a new user namespace, in a network
   namespace with one link; a failing step is reported with its stage. */
static void test_spawn_ns(void) {
  if (!user_namespaces) return;
  unsigned char buf[4096];
  char want[64];
  const char *id[] = {"sh", "-c", "echo $(id -u):$(id -g) $(ls /sys/class/net | wc -l)"};
  set_strings(id, 3);
  int64_t pid = ec_spawn_ns(0, 2, 0, 0, 3, 0, 1 | 2 | 256);
  CHECK(pid > 0);
  if (pid <= 0) return;
  int32_t rd = (int32_t)out_u32(4);
  CHECK(ec_read_fd(rd, 4000) > 0);
  take(buf, sizeof buf);
  CHECK(strncmp((const char *)buf, "0:0 ", 4) == 0);
  ec_fd_close(rd);
  EQI(ec_wait((int32_t)pid, 0), 0);
  /* without 256 it keeps its ids */
  const char *who[] = {"sh", "-c", "echo $(id -u):$(id -g)"};
  set_strings(who, 3);
  pid = ec_spawn_ns(0, 2, 0, 0, 3, 0, 1);
  CHECK(pid > 0);
  if (pid <= 0) return;
  rd = (int32_t)out_u32(4);
  CHECK(ec_read_fd(rd, 4000) > 0);
  take(buf, sizeof buf);
  snprintf(want, sizeof want, "%u:%u\n", (unsigned)geteuid(), (unsigned)getegid());
  CHECK(strcmp((const char *)buf, want) == 0);
  ec_fd_close(rd);
  EQI(ec_wait((int32_t)pid, 0), 0);
  /* the other options still apply (a directory), and an exec failure is still stage 23 */
  const char *pwd[] = {"pwd", "/"};
  set_strings(pwd, 2);
  pid = ec_spawn_ns(0, 2, 0, 8, 1, 0, 1 | 2 | 16 | 256);
  CHECK(pid > 0);
  if (pid > 0) {
    rd = (int32_t)out_u32(4);
    EQI(ec_read_fd(rd, 100), 2);
    ec_fd_close(rd);
    EQI(ec_wait((int32_t)pid, 0), 0);
  }
  const char *none[] = {"/nonexistent/eider-ns-test"};
  set_strings(none, 1);
  EQI(ec_spawn_ns(0, 0, 0, 0, 1, 0, 1 | 256), -ENOENT);
  EQI(out_u32(0), 23);
  /* a network namespace alone needs privilege: stage 24 for an ordinary user */
  if (geteuid() != 0) {
    const char *t[] = {"true"};
    set_strings(t, 1);
    EQI(ec_spawn_ns(0, 0, 0, 0, 1, 0, 2), -EPERM);
    EQI(out_u32(0), 24);
  }
}
#endif

int main(void) {
  test_arguments();
#if defined(__linux__)
  test_netlink();
  test_unshare_setns();
  test_spawn_ns();
#else
  EQI(ec_unshare(2), -ENOSYS);
  EQI(ec_netlink_open(0, -1), -ENOSYS);
#endif
  printf("%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
