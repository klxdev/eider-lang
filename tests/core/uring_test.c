// Tests for the file operations of tasks on io_uring (core/eider_core.c "io_uring", core/ABI.md
// "Async file I/O"), and for what the core does where the kernel lacks or forbids what it would
// like to use. Built with eider_rt.c and eider_core.c (-DEC_TEST_HOOKS); run by tests/core/run.sh.
//
// The same workload (whole files, positional reads and writes, fsync, open, stat, errors, many
// tasks at once, more requests than the ring holds, a fork) runs in a process of its own for
// each case, and must give the same results in all of them:
//   ring     as the system is: through the ring if it has one (the test says so if it has not)
//   cold     the same with every read sent to the ring, as if nothing were in the page cache
//   wring    the same with every write sent to the ring, as if each would have to wait
//   off      EIDER_IO_URING=off
//   eperm    io_uring_setup refused with EPERM by a seccomp filter (a container's policy)
//   enosys   io_uring_setup answered ENOSYS (a kernel without io_uring)
//   threads  EIDER_TASKS=threads: no tasks, so no ring
// and one more for #53:
//   nopwait2 epoll_pwait2 answered ENOSYS: waits with a timeout in nanoseconds still end, not early
#define _GNU_SOURCE 1

#include "../../core/eider_rt.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

void ec_in_set(const uint8_t *p, uint64_t n);
void ec_in_append(const uint8_t *p, uint64_t n);
int64_t ec_out_len(void);
int64_t ec_out_copy(uint8_t *dst, uint64_t n, int64_t from);
int64_t ec_read_file(void);
int64_t ec_write_file(int32_t append);
int64_t ec_write_file_mode(int32_t append, int32_t mode);
int64_t ec_fd_open(int32_t flags, int32_t mode);
int64_t ec_fd_close(int32_t fd);
int64_t ec_fd_pread(int32_t fd, int64_t max, int64_t off);
int64_t ec_fd_pwrite(int32_t fd, int64_t off);
int64_t ec_fd_sync(int32_t fd, int32_t data_only);
int64_t ec_stat(int32_t follow);
int64_t ec_io_uring(int32_t q);
int64_t ec_fd_wait_ns(int32_t fd, int32_t interest, int64_t timeout_ns);
int64_t ec_poll_new(void);
int64_t ec_poll_wait_ns(int32_t pfd, int32_t max, int64_t timeout_ns);
int64_t ec_sleep_ns(int64_t ns);
extern atomic_int ec_test_cold_reads;
extern atomic_int ec_test_ring_writes;

static atomic_int failures, checks;
static void check(int ok, const char *what, int line) {
  atomic_fetch_add(&checks, 1);
  if (!ok) {
    atomic_fetch_add(&failures, 1);
    fprintf(stderr, "FAIL uring_test.c:%d: %s\n", line, what);
  }
}
#define CHECK(c) check((c) ? 1 : 0, #c, __LINE__)
#define EQI(e, want) check((int64_t)(e) == (int64_t)(want), #e " == " #want, __LINE__)

static char dir[200];

/* in = path, or path NUL data */
static void set_path(const char *path) { ec_in_set((const uint8_t *)path, strlen(path)); }
static void set_path_data(const char *path, const uint8_t *d, size_t n) {
  ec_in_set((const uint8_t *)path, strlen(path) + 1);
  ec_in_append(d, n);
}

/* byte i of the pattern of task `id` */
static uint8_t pat(int id, size_t i) { return (uint8_t)((i * 31 + (size_t)id * 7 + (i >> 8)) & 0xff); }

static int out_is(int id, size_t from, size_t n) {
  if (ec_out_len() != (int64_t)n) return 0;
  uint8_t *b = malloc(n + 1);
  ec_out_copy(b, n, 0);
  int ok = 1;
  for (size_t i = 0; i < n && ok; i++) ok = b[i] == pat(id, from + i);
  free(b);
  return ok;
}

static uint64_t out_u64(int at) {
  uint8_t b[8];
  ec_out_copy(b, 8, at);
  uint64_t v = 0;
  for (int i = 7; i >= 0; i--) v = (v << 8) | b[i];
  return v;
}

/* What one task (or the main thread) does, with files of its own. `big` is the size of its
   whole-file round trip. */
static void work(int id, size_t big) {
  char path[300], other[300];
  snprintf(path, sizeof path, "%s/f%d", dir, id);
  snprintf(other, sizeof other, "%s/g%d", dir, id);
  uint8_t *d = malloc(big + 1);
  for (size_t i = 0; i < big; i++) d[i] = pat(id, i);

  /* a whole file: written, read back, appended to, read back */
  set_path_data(path, d, big);
  EQI(ec_write_file(0), 0);
  set_path(path);
  EQI(ec_read_file(), big);
  CHECK(out_is(id, 0, big));
  set_path_data(path, d + big / 2, big - big / 2);
  EQI(ec_write_file(1), 0);
  set_path(path);
  EQI(ec_read_file(), big + (big - big / 2));
  set_path_data(path, d, 10); /* replaced: shorter now */
  EQI(ec_write_file(0), 0);
  set_path(path);
  EQI(ec_read_file(), 10);
  CHECK(out_is(id, 0, 10));

  /* a created file's mode, and stat */
  set_path_data(other, d, 1000);
  EQI(ec_write_file_mode(0, 0600), 0);
  set_path(other);
  EQI(ec_stat(1), 0);
  EQI(ec_out_len(), 40);
  EQI(out_u64(0), 1000);  /* size */
  EQI(out_u64(8), 1);     /* a file */
  EQI(out_u64(16), 0600); /* mode */
  CHECK(out_u64(24) > 1600000000ull * 1000000000ull); /* modified after 2020 */
  set_path(dir);
  EQI(ec_stat(0), 0);
  EQI(out_u64(8), 2); /* a directory */

  /* positional writes and reads on one descriptor, fsync and fdatasync in between */
  set_path(other);
  int64_t fd = ec_fd_open(2 | 4 | 16, 0644); /* read-write, create, truncate */
  CHECK(fd >= 0);
  size_t chunk = 7000;
  for (size_t off = 0; off + chunk <= 70000; off += chunk) {
    ec_in_set(d + off % (big > chunk ? big - chunk : 1), chunk);
    EQI(ec_fd_pwrite((int32_t)fd, (int64_t)off), chunk);
  }
  EQI(ec_fd_sync((int32_t)fd, 0), 0);
  EQI(ec_fd_sync((int32_t)fd, 1), 0);
  for (size_t off = 0; off + chunk <= 70000; off += chunk) {
    EQI(ec_fd_pread((int32_t)fd, (int64_t)chunk, (int64_t)off), chunk);
    CHECK(out_is(id, off % (big > chunk ? big - chunk : 1), chunk));
  }
  EQI(ec_fd_pread((int32_t)fd, 100, 69990), 10); /* short at the end */
  EQI(ec_fd_pread((int32_t)fd, 100, 70000), 0);  /* nothing past it */
  EQI(ec_out_len(), 0);
  EQI(ec_fd_pread((int32_t)fd, 0, 0), -EINVAL);
  EQI(ec_fd_pread((int32_t)fd, 10, -1), -EINVAL);
  EQI(ec_fd_close((int32_t)fd), 0);

  /* errors are the system call's */
  snprintf(path, sizeof path, "%s/missing%d/x", dir, id);
  set_path(path);
  EQI(ec_read_file(), -ENOENT);
  EQI(ec_out_len(), 0);
  set_path(path);
  EQI(ec_fd_open(0, 0), -ENOENT);
  set_path(path);
  EQI(ec_stat(1), -ENOENT);
  set_path_data(path, d, 5);
  EQI(ec_write_file(0), -ENOENT);
  set_path_data(path, d, 5);
  EQI(ec_write_file_mode(0, 0644), -ENOENT);
  set_path(dir);
  EQI(ec_read_file(), -EIO); /* a directory opens and cannot be read */
  ec_in_set(d, 4);
  EQI(ec_fd_pwrite(-1, 0), -EBADF);
  EQI(ec_fd_pread(1000000, 10, 0), -EBADF);
  EQI(ec_fd_sync(-1, 0), -EBADF);
  set_path(other);
  EQI(ec_fd_open(0 | 4 | 8, 0644), -EEXIST); /* create, exclusive: it is there */
  free(d);
}

static void *work_task(void *arg) {
  work((int)(intptr_t)arg, 20000 + 997 * (size_t)(intptr_t)arg);
  return NULL;
}

/* a write on a descriptor that writes through to the disk (O_SYNC): the write that is slow, so
   it parks the task whatever the file system says about writes that do not wait */
static void *osync_task(void *arg) {
  (void)arg;
  char path[300];
  snprintf(path, sizeof path, "%s/osync", dir);
  int fd = open(path, O_RDWR | O_CREAT | O_SYNC, 0644);
  CHECK(fd >= 0);
  int64_t before = ec_io_uring(1);
  for (int i = 0; i < 8; i++) {
    ec_in_set((const uint8_t *)"through", 7);
    EQI(ec_fd_pwrite(fd, i * 7), 7);
  }
  *(int64_t *)arg = ec_io_uring(1) - before;
  EQI(ec_fd_pread(fd, 100, 0), 56);
  close(fd);
  return NULL;
}

/* fsync from more tasks at once than the ring has room for: the rest make the system call */
static int sync_fd;
static void *sync_task(void *arg) {
  (void)arg;
  ec_in_set((const uint8_t *)"x", 1);
  EQI(ec_fd_pwrite(sync_fd, 0), 1);
  EQI(ec_fd_sync(sync_fd, 1), 0);
  return NULL;
}

/* a FIFO: the open for reading waits until there is a writer */
static char fifo[300];
static void *fifo_reader(void *arg) {
  set_path(fifo);
  int64_t fd = ec_fd_open(0, 0);
  __atomic_store_n((int64_t *)arg, fd, __ATOMIC_SEQ_CST);
  return NULL;
}

static int scenario(const char *name) {
  int forced = strcmp(name, "cold") == 0 || strcmp(name, "wring") == 0;
  int ring_expected = strcmp(name, "ring") == 0 || forced;
  int64_t st = ec_io_uring(0);
  if (strcmp(name, "off") == 0) EQI(st, 0);
  if (strcmp(name, "eperm") == 0) EQI(st, -EPERM);
  if (strcmp(name, "enosys") == 0) EQI(st, -ENOSYS);
  if (ring_expected && st != 1) printf("note: no io_uring here (%s): the system calls were tested\n", strerror((int)-st));
  if (strcmp(name, "cold") == 0) atomic_store(&ec_test_cold_reads, 1);
  if (strcmp(name, "wring") == 0) atomic_store(&ec_test_ring_writes, 1);

  work(1000, 3 * 1024 * 1024 + 17); /* the main thread: a thread, never the ring */
  EQI(ec_io_uring(1), 0);

  enum { N = 48 };
  static ei_thread th[N];
  for (int i = 0; i < N; i++) ei_thread_start(&th[i], work_task, (void *)(intptr_t)i);
  for (int i = 0; i < N; i++) {
    ei_thread_join(&th[i]);
    ei_thread_destroy(&th[i]);
  }
  ei_thread bigt;
  ei_thread_start(&bigt, work_task, (void *)(intptr_t)5000); /* 5 MB in one file */
  ei_thread_join(&bigt);
  ei_thread_destroy(&bigt);
  int64_t done = ec_io_uring(1);
  if (st == 1 && strcmp(name, "threads") != 0) CHECK(done > (forced ? N * 10 : N)); /* the tasks' operations went through the ring */
  else EQI(done, 0);

  int64_t through = -1;
  ei_thread os;
  ei_thread_start(&os, osync_task, &through);
  ei_thread_join(&os);
  ei_thread_destroy(&os);
  if (st == 1 && strcmp(name, "threads") != 0) CHECK(through >= 8);
  else EQI(through, 0);

  /* more at once than the ring holds */
  enum { M = 700 };
  static ei_thread sy[M];
  char path[300];
  snprintf(path, sizeof path, "%s/sync", dir);
  sync_fd = open(path, O_RDWR | O_CREAT, 0644);
  CHECK(sync_fd >= 0);
  for (int i = 0; i < M; i++) ei_thread_start(&sy[i], sync_task, NULL);
  for (int i = 0; i < M; i++) {
    ei_thread_join(&sy[i]);
    ei_thread_destroy(&sy[i]);
  }
  close(sync_fd);

  /* an open that waits, as open(2) does (opens do not go through the ring: the kernel would try
     this one with O_NONBLOCK and answer at once) */
  snprintf(fifo, sizeof fifo, "%s/fifo", dir);
  CHECK(mkfifo(fifo, 0600) == 0);
  int64_t rfd = -2;
  ei_thread fr;
  ei_thread_start(&fr, fifo_reader, &rfd);
  ec_sleep_ns(50 * 1000 * 1000);
  EQI(__atomic_load_n(&rfd, __ATOMIC_SEQ_CST), -2); /* still waiting for a writer (read while the task may store) */
  int wfd = open(fifo, O_WRONLY);
  CHECK(wfd >= 0);
  ei_thread_join(&fr);
  ei_thread_destroy(&fr);
  CHECK(rfd >= 0);
  close(wfd);
  close((int)rfd);

  /* a fork: the child has no tasks and no ring, and its file operations work */
  fflush(stdout);
  pid_t pid = fork();
  if (pid == 0) {
    int before = atomic_load(&failures);
    work(2000, 50000);
    _exit(atomic_load(&failures) == before && ec_io_uring(1) == 0 ? 0 : 1);
  }
  int ws = -1;
  CHECK(waitpid(pid, &ws, 0) == pid && WIFEXITED(ws) && WEXITSTATUS(ws) == 0);
  /* and the parent's ring is as it was */
  ei_thread again;
  ei_thread_start(&again, work_task, (void *)(intptr_t)77);
  ei_thread_join(&again);
  ei_thread_destroy(&again);
  if (st == 1 && strcmp(name, "threads") != 0) CHECK(ec_io_uring(1) > done);
  return 0;
}

/* waits with a timeout in nanoseconds where the kernel has no epoll_pwait2 */
static void *wait_task(void *arg) {
  int *fds = arg;
  struct timespec a, b;
  int bad = 0;
  for (int i = 0; i < 20; i++) {
    clock_gettime(CLOCK_MONOTONIC, &a);
    if (ec_fd_wait_ns(fds[0], 1, 300000) != 0) bad++;
    clock_gettime(CLOCK_MONOTONIC, &b);
    if ((b.tv_sec - a.tv_sec) * 1000000000 + (b.tv_nsec - a.tv_nsec) < 300000) bad++;
  }
  fds[2] = bad;
  return NULL;
}

static void scenario_nopwait2(void) {
  int fds[3] = {-1, -1, -1};
  CHECK(pipe(fds) == 0);
  ei_thread t;
  ei_thread_start(&t, wait_task, fds);
  ei_thread_join(&t);
  ei_thread_destroy(&t);
  EQI(fds[2], 0);
  int64_t p = ec_poll_new();
  struct timespec a, b;
  clock_gettime(CLOCK_MONOTONIC, &a);
  EQI(ec_poll_wait_ns((int32_t)p, 4, 300000), 0);
  clock_gettime(CLOCK_MONOTONIC, &b);
  CHECK((b.tv_sec - a.tv_sec) * 1000000000 + (b.tv_nsec - a.tv_nsec) >= 300000);
  close((int)p);
}

/* Makes system call `nr` fail with `err` for this process from now on (a seccomp filter):
   0, or -1 where the system does not let us. */
static int deny(int nr, int err) {
  struct sock_filter f[] = {
    BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, (unsigned)nr, 0, 1),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | ((unsigned)err & SECCOMP_RET_DATA)),
    BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
  };
  struct sock_fprog prog = {4, f};
  if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0) return -1;
  return prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &prog);
}

static void rm_rf(const char *d) {
  char cmd[400];
  snprintf(cmd, sizeof cmd, "rm -rf '%s'", d);
  if (system(cmd) != 0) fprintf(stderr, "cannot remove %s\n", d);
}

int main(int argc, char **argv) {
  static const char *names[] = {"ring", "cold", "wring", "off", "eperm", "enosys", "threads", "nopwait2"};
  if (argc < 2) {
    /* each case in a process of its own */
    int bad = 0;
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
      fflush(stdout);
      pid_t pid = fork();
      if (pid == 0) {
        execl(argv[0], argv[0], names[i], (char *)NULL);
        _exit(127);
      }
      int ws = -1;
      if (waitpid(pid, &ws, 0) != pid || !WIFEXITED(ws) || WEXITSTATUS(ws) != 0) {
        printf("FAIL case %s (status %d)\n", names[i], ws);
        bad++;
      }
    }
    printf("%d cases, %d failed\n", (int)(sizeof names / sizeof names[0]), bad);
    return bad ? 1 : 0;
  }
  const char *name = argv[1];
  setenv("EIDER_WORKERS", "3", 1);
  unsetenv("EIDER_IO_URING");
  unsetenv("EIDER_TASKS");
  if (strcmp(name, "off") == 0) setenv("EIDER_IO_URING", "off", 1);
  if (strcmp(name, "threads") == 0) setenv("EIDER_TASKS", "threads", 1);
  int denied = 0;
  if (strcmp(name, "eperm") == 0) denied = deny(425 /* io_uring_setup */, EPERM);
  if (strcmp(name, "enosys") == 0) denied = deny(425, ENOSYS);
  if (strcmp(name, "nopwait2") == 0) denied = deny(441 /* epoll_pwait2 */, ENOSYS);
  if (denied != 0) {
    printf("case %s: skipped (no seccomp filter here: %s)\n", name, strerror(errno));
    return 0;
  }
  ei_set_file("uring_test");
  const char *tmp = getenv("TMPDIR");
  snprintf(dir, sizeof dir, "%s/eider-uring-%s-%d", tmp && *tmp ? tmp : "/tmp", name, (int)getpid());
  CHECK(mkdir(dir, 0700) == 0);
  if (strcmp(name, "nopwait2") == 0) scenario_nopwait2();
  else scenario(name);
  rm_rf(dir);
  printf("case %s: %d checks, %d failed\n", name, atomic_load(&checks), atomic_load(&failures));
  return atomic_load(&failures) ? 1 : 0;
}
