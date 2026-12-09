# Runtime capability sandbox (#84)

Status: a proposal, implemented as an opt-in for Linux on x86-64 and AArch64. It is
off unless a program is built with `--sandbox`. Whether it becomes a default, and the points
under "To decide", are open.

## Goal

Capabilities are checked when a program is compiled: a function that calls `fs.read` must say
`uses fs`, and so must its callers, up to `main`. The check sees Eider code. It does not see
what the C core does when a bug in it is exploited, what a C library linked through `ffi`
does, or what generated code does if the compiler is wrong. For those the capability set of
`main` is a claim nobody enforces.

With `--sandbox` the generated `main` hands that set to the operating system before anything
else runs: the process gives up, for good, the system calls and the parts of the file system
and the network that `main` did not declare. A bug below the compiler's check then meets the
kernel's refusal.

It is a second line, coarser than the first. The compiler knows which function may open a
file; the kernel only knows that this process may. What it cannot do is listed under "What it
does not protect against", and that list is long on purpose.

## Using it

```text
eiderc build --sandbox app.ei -o app      # also: eiderc run --sandbox app.ei
```

or, for every program of a package, in its `eider.toml`:

```toml
[package]
name = "app"
sandbox = true
```

`--no-sandbox` overrides the manifest. The setting counts for the package of the entry file
only (a dependency cannot switch it on or off), and only for programs that `build` and `run`
make: a test driver (`eiderc test`), a library (`--lib`) and a WebAssembly module have no `main`
whose capabilities could be applied, and `--sandbox` with them, or with `--profile` (the
profiler opens its output file when the program ends), is a usage error. A package with
`sandbox = true` built with `--profile` is built without the sandbox.

At run time the environment variable `EIDER_SANDBOX` changes what a `--sandbox` program does:

| Value | Effect |
|---|---|
| unset, or anything else | apply what the kernel offers; where it offers nothing, run without |
| `off` | apply nothing (the opt-out) |
| `strict` | refuse to start (a message on stderr, exit 101) unless every layer the capability set calls for is applied: the seccomp filter, and Landlock where `fs` or `net` is missing (ABI 4 for the TCP rules where `net` is missing) |
| `report` | as unset, and one line on stderr saying what was applied: `eider: sandbox: seccomp allow-list, landlock abi 6, capabilities io clock` |

The variable is read by the program that confines itself, so whoever starts the program can
turn the sandbox off. That is intended: the sandbox defends against the program's own bugs,
not against its operator. A program built without `--sandbox` does not read the variable and
contains no call into the sandbox.

## How the capability set reaches the runtime

The compiler's IR keeps each function's `uses` clause (`ir.Fn.caps`). When it emits the
program entry (`llvm.ei`, `main_fn`), a `--sandbox` build turns the clause of `main` into a
mask, bit i for capability i of `types.cap_name` (`io` 1, `clock` 2, `fs` 4, `net` 8,
`threads` 16, `ffi` 32, `python` 64, `js` 128, `wasm` 256, `sysadmin` 512), and the generated
C `main` becomes

```text
call void @ec_sandbox(i64 <mask>)
%r = call i32 @ei_main(ptr @ei_main_body)
```

Bit 16 of the mask (65536) is not a capability: the compiler sets it when the program has
unmanaged code outside core and std (an `extern` function, an `unsafe fn` or an `unsafe` block
in the program or a package, which is what `eiderc caps` reports as `ffi`; or a C library
linked with `-l`, an `[ffi] libs` entry or a crypto backend). A package's `ffi` is granted in
`eider.toml` and never shows in `main`'s clause, so the clause alone would not say.

`ec_sandbox` (core/eider_sandbox.inc, part of eider_core.c) runs on the C main thread before
`ei_main` starts the Eider main thread, the workers, the monitor or anything else, so every
thread the runtime starts inherits the filter and the Landlock domain. Without `--sandbox`
the call is not emitted and nothing of this runs (`emit-llvm` shows it; tests/sandbox/run.sh
checks it).

## Three shapes of filter

What can be enforced depends on what else the process contains.

| Program | seccomp filter | A refused call |
|---|---|---|
| no unmanaged code outside core, cannot start processes | **allow-list**: the calls in the table that the capability set covers; every other call is refused | ends the program (below) |
| unmanaged code outside core (`ffi` in `main`, or bit 16) | **deny-list**: the calls in the table that the capability set does not cover are refused; a call that is not in the table goes through | ends the program |
| `io`, `fs` and `net` (it may start other programs, which inherit the filter) | **deny-list**, which leaves only the `sysadmin` group to refuse | fails with `EPERM` |
| `io`, `fs`, `net` and `sysadmin` | nothing: there is nothing left to refuse | |

Why unmanaged code makes it coarse: the allow-list is the set of calls the core and the C
library make on behalf of Eider code, found by reading the core and confirmed by running the
test suites (below). A C library may call anything (`getpriority`, `shmget`, `mlock`), and
which of those are harmless cannot be decided for it here; an allow-list would end such a
program at its first unlisted call. So with unmanaged code the filter refuses what belongs to
a capability the program lacks, and lets the unknown rest through. That still does what the
issue asks: C code in a program without `fs` cannot open a file for writing, and in a program
without `net` cannot make a socket. It is weaker in that a system call the table has never
heard of (a new kernel's) is let through, where the allow-list refuses it.

Why child processes make it coarser still: running another program needs `io`, `fs` and `net`
together (docs/site/reference/capabilities.md: "the child can do anything"), and a seccomp
filter is inherited across `execve` and cannot be taken off. The child is an arbitrary
program, so the filter must let through whatever it may need; and a child has no handler for
the refusal, so the refusal is an error code, `EPERM`, which is what programs already get in a
container (Docker's default profile answers the same calls the same way). What remains
refused is the `sysadmin` group, for the program and for everything it starts. A consequence
to know: `no_new_privs` (below) is inherited as well, so a set-user-ID program the child
starts (`sudo`, `ping` with file capabilities) runs without its extra privileges.

## The capabilities, one by one

The table of system calls is `sb_calls` in core/eider_sandbox.inc: about 290 calls, each in a
group. A group is allowed when the capability set says so.

| Group | Allowed with | System calls |
|---|---|---|
| base | always | see "What the runtime always needs" |
| fs | `fs` | paths: `open`/`openat`/`openat2` (see below), `creat`, `truncate`, `mkdir*`, `rmdir`, `unlink*`, `rename*`, `link*`, `symlink*`, `chmod`/`fchmodat*`, `chown` family, `utime*`/`utimensat`, `mknod*`, `statfs`, `chdir`, `fchdir`, `umask`, the xattr calls, `inotify_*`, `sync`, `syncfs`; descriptors, where std/fs is what uses them: `fsync`, `fdatasync`, `ftruncate`, `fallocate`, `fchmod`, `fchown`, `flock`, `fstatfs` |
| looking at a path | `fs`, `net` or `sysadmin` | `stat`, `lstat`, `newfstatat`, `statx`, `access`, `faccessat*`, `readlink*`, `getdents*`, `getcwd` |
| io_uring | `fs` and `net` | `io_uring_setup`, `io_uring_enter`, `io_uring_register` |
| net | `net` | `socket` (any family), `socketpair`, `connect`, `accept`, `accept4`, `listen`, `shutdown`, `getpeername`, `sendmmsg`, `recvmmsg` |
| a socket's own calls | `net` or `sysadmin` | `bind`, `getsockname`, `sendto`, `recvfrom`, `sendmsg`, `recvmsg`, `setsockopt`, `getsockopt`; with `sysadmin` alone `socket` only for `AF_NETLINK` |
| other processes | `io`, `fs` and `net` | `fork`, `vfork`, `clone` without `CLONE_THREAD`, `clone3`, `execve`, `execveat`, `wait4`, `waitid`, `kill`, `tkill`, `tgkill` for another process, `rt_sigqueueinfo`, `rt_tgsigqueueinfo`, `setpgid`, `getpgid`, `getpgrp`, `setsid`, `getsid`, `pidfd_*`, `kcmp`, `process_madvise`, `process_mrelease`, `prlimit64` of another process |
| the system | `sysadmin` | `mount`, `umount2`, the new mount calls, `pivot_root`, `chroot`, `unshare`, `setns`, `clone` of a thread into new namespaces, `swapon`/`swapoff`, `reboot`, `sethostname`, `setdomainname`, setting the clock, the module calls, `kexec_*`, `acct`, `quotactl*`, `iopl`, `ioperm`, `syslog`, `ptrace`, `process_vm_readv`/`writev`, `bpf`, `perf_event_open`, `userfaultfd`, `fanotify_*`, `name_to_handle_at`, `open_by_handle_at`, the `set*uid`/`set*gid` calls, `setgroups`, `capset`, `personality`, the key calls, `vhangup`, `lsm_set_self_attr`; the ioctls `TIOCSTI` and `TIOCLINUX` |

What each capability means for the sandbox:

- **`io`** (standard streams, arguments, environment, exit): not confined. `read` and `write`
  on descriptors that are open are in the base group, because the runtime itself writes trap
  messages and wakes its threads through descriptors, and the filter cannot tell whose
  descriptor a number is. A program without `io` can still write to descriptor 1 through C.
- **`clock`**: not confined. Reading the clock goes through the vDSO and never enters the
  kernel; sleeping and timers are what the scheduler does for every program. Setting the clock
  is `sysadmin`.
- **`threads`**: not confined. The Eider `main` runs on a thread of its own, the scheduler has
  workers, a monitor and a reaper, and name lookups run on a thread, whatever `main` declares;
  a thread a C library starts is the same system call. What the filter does check is that
  `clone` makes a thread (`CLONE_THREAD`) and not a process. `clone3` passes its flags behind a
  pointer the filter cannot read, so it is answered `ENOSYS` (the C library then uses `clone`)
  unless the program may start processes.
- **`fs`**: without it, nothing in the fs group. Looking at a path (the second group, and
  opening for reading) is answered `EACCES` instead of ending the program, because the C
  library does it on its own account and takes "no" for an answer: glibc reads
  `/sys/devices/system/cpu/online` to count processors (the scheduler asks at the first
  `spawn`) and `/proc/sys/vm/overcommit_memory` when it trims a thread's heap, and then
  falls back. Opening for writing, creating, removing and the rest end the program. Landlock
  (below) denies the whole file system as a second layer. Also gone: io_uring (file
  operations of tasks become plain system calls, as with `EIDER_IO_URING=off`), and
  `/proc/self/cmdline`, which `env.args()` reads: `ec_sandbox` reads it once before it closes
  the door, and `ec_args` answers from that copy.
- **`net`**: without it, no socket can be made and none of the socket calls work, on a socket
  the program inherited either (a server started through socket activation needs `net`; it
  can still `read` and `write` the descriptor). Landlock denies TCP `bind` and `connect` (ABI
  4) and connecting to abstract Unix sockets of other processes (ABI 6) as a second layer.
  With `net` and without `fs`, see "`net` without `fs`".
- **`ffi`**: selects the deny-list (above). It grants nothing.
- **`sysadmin`**: allows the last group, `ioctl` without restriction, and opening files (std/tun
  opens `/dev/net/tun`; with `sysadmin` and no `fs`, Landlock allows that one path).
- **`python`, `js`, `wasm`**: reserved names, no effect.

`ioctl` is filtered by request, since it is a door to everything a driver offers. A program
with none of `fs`, `net` and `sysadmin` and no unmanaged code gets the requests stdio and the
core make of a descriptor (`TCGETS`, `TCGETS2`, `TIOCGWINSZ`, `FIONREAD`, `FIONBIO`,
`FIOCLEX`, `FIONCLEX`); every other program gets all requests except `TIOCSTI` and
`TIOCLINUX` (typing into the terminal the program was started from), which need `sysadmin`.

### `net` without `fs`

Name resolution is `getaddrinfo`, and the C library reads files inside it: `/etc/resolv.conf`,
`/etc/hosts`, `/etc/nsswitch.conf`, `/etc/gai.conf`, `/etc/services`, and on glibc the NSS
modules it loads from the library directories. So with `net`, opening for reading and looking
at paths are allowed by the system call filter, which cannot see the path, and Landlock says
which paths: read-only access beneath `/etc`, `/lib`, `/lib64`, `/usr/lib`, `/usr/lib64`,
`/usr/share/zoneinfo`, `/run/systemd/resolve`, `/run/resolvconf`, `/run/NetworkManager`,
`/run/nscd`, `/var/run/nscd` and `/var/db` (those that exist). Directories and not the single
files, because the files are replaced by renaming (a network manager rewriting `resolv.conf`):
a rule on a file belongs to the old file, and a long-running program would lose name
resolution at the next change. The price is that such a program can read everything under
`/etc` that its user can read.

On a kernel without Landlock this narrowing is missing: a program with `net` and without `fs`
can open any file its user can read (it still cannot write, create, remove or list
attributes). `EIDER_SANDBOX=strict` refuses to start in that case.
tests/sandbox/unmanaged_net_read.ei shows both.

### Child processes and `ffi`, exactly

- A program with `io`, `fs` and `net` can start children. Its filter is the deny-list with
  `EPERM`; it refuses the `sysadmin` group and the two terminal ioctls and nothing else, for
  the program and all its descendants. No Landlock rules apply (both `fs` and `net` are
  there). With `sysadmin` as well, nothing is installed, not even `no_new_privs`.
- A program without one of the three cannot start a process at all: `fork`, `execve` and
  `clone` of a process are refused, so nothing inherits anything.
- A program with unmanaged code (and not all of `io`, `fs`, `net`) gets the deny-list with the
  ending refusal. Refused for it: the groups of the capabilities it lacks, and io_uring
  unless it has `fs` and `net`. Let through: every system call that is not in the table.
  Landlock applies as for any program (deny all files without `fs`, TCP without `net`), and
  there it is an allow-list, so the file system and TCP are covered even for calls the table
  does not know.

## What the runtime always needs

The base group, whatever `main` declares. It was derived by reading the system calls and C
library calls of core/eider_rt.c and core/eider_core.c, and then checked by running the
suites under the sandbox ("Tests").

| Need | System calls |
|---|---|
| memory (malloc, thread and task stacks, slabs) | `mmap`, `munmap`, `mprotect`, `madvise`, `brk`, `mremap`, `msync`, `mincore`, `membarrier` |
| threads: the Eider main thread, workers, the monitor, the io_uring reaper, the name-lookup thread, a `spawn_thread` | `clone` with `CLONE_THREAD`, `set_robust_list`, `get_robust_list`, `set_tid_address`, `rseq`, `sched_yield`, `sched_getaffinity` (the worker count), `sched_getparam`, `sched_getscheduler`, `sched_get_priority_*`, `getcpu`, `arch_prctl`, `prctl` (names, queries, `no_new_privs`, seccomp) |
| waiting and waking | `futex` and the newer futex calls, `epoll_create*`, `epoll_ctl`, `epoll_wait`, `epoll_pwait`, `epoll_pwait2`, `eventfd*`, `poll`, `ppoll`, `select`, `pselect6`, `pipe`, `pipe2` |
| signals (the stack overflow handler, std/signal's pipe, `abort`, the profiler's timers) | `rt_sigaction` (not for `SIGSYS`), `rt_sigprocmask`, `rt_sigreturn`, `rt_sigpending`, `rt_sigtimedwait`, `rt_sigsuspend`, `sigaltstack`, `signalfd*`, `tgkill` to a thread of this process |
| the clock and timers | `clock_gettime`, `clock_getres`, `clock_nanosleep`, `nanosleep`, `gettimeofday`, `time`, `getitimer`, `setitimer`, `alarm`, `pause`, `timer_*`, `timerfd_*` |
| descriptors that are open | `read`, `write`, `readv`, `writev`, `pread64`, `pwrite64`, `preadv*`, `pwritev*`, `lseek`, `close`, `close_range`, `dup*`, `fcntl`, `fstat`, `newfstatat` and `statx` with `AT_EMPTY_PATH`, `ioctl` (the requests above) |
| what the process is | `getpid`, `gettid`, `getppid`, the `get*uid`/`get*gid` calls, `getgroups`, `uname`, `sysinfo`, `getrlimit`, `prlimit64` of itself, `getrusage`, `times`, `getrandom` |
| ending | `exit`, `exit_group`, `restart_syscall` |
| narrowing further | `seccomp`, `landlock_*` |

io_uring is not in it. A ring's operations (open, unlink, rename, socket, connect, ...) are
carried out by the kernel without passing the system call filter, so a ring is a way around
the filter for everything `fs` and `net` cover. The core uses its ring for file reads, writes
and sync only; unmanaged code would not be so modest. So `io_uring_setup` succeeds only with
both `fs` and `net`, and is otherwise answered `ENOSYS`, which the core already handles (the
operations become plain system calls; tests/core/uring_test.c has that case since #41). The
cost is that a sandboxed program with `fs` and without `net` does its file I/O from tasks with
blocking calls ("Known limits" of docs/runtime.md gives the numbers for `EIDER_IO_URING=off`).

Both configurations of the scheduler are covered by the same list: tasks (workers, reactor,
`epoll`) and `EIDER_TASKS=threads` (one OS thread per spawn, `poll` on a thread's own waker).
The profiler is not: `--sandbox` and `--profile` do not combine.

## A refused call

Decided: **the program ends**, with a line on stderr that names the call and the capability,
and exit code 101 like a trap:

```text
eider: runtime error: sandbox: system call socket needs capability `net`, which `main` does not declare
```

Why not an error return (`EPERM`) everywhere:

- A program whose `uses` clauses are true never makes a refused call: the compiler already
  rejected the Eider code that would. So a refused call means a bug below the compiler or
  hostile code. Carrying on is not what anyone wants then.
- An error return surfaces far from its cause, as "permission denied" for a file that is there
  and readable, or is swallowed by a library that falls back to something else.
- It tells the developer which capability to declare, which an error number cannot.

How: the filter answers `SECCOMP_RET_TRAP` with the group in its data; the kernel delivers
`SIGSYS` to the calling thread; `ec_sandbox` installed a handler that formats the line with
`write(2)`, flushes what `print` buffered if no thread is inside stdio, and calls `_exit(101)`.
The system call itself is never made. It cannot be contained by `Task.catch`.

The exceptions, each because someone is known to ask and to accept "no":

| Call | Answer | Who asks |
|---|---|---|
| looking at a path, opening for reading (no `fs`, no `net`) | `EACCES` | the C library (processor count, heap trimming, time zone, locale); the same answer Landlock gives |
| `clone3` (no processes) | `ENOSYS` | the C library's `pthread_create`, which then uses `clone` |
| `io_uring_setup` (not both `fs` and `net`) | `ENOSYS` | the core, which then uses system calls |
| `openat2` (no `fs`, no `sysadmin`) | `ENOSYS` | its flags are behind a pointer; callers fall back to `openat` |
| `rt_sigaction` for `SIGSYS` | `EPERM` | nobody; it keeps the handler in place |
| everything, in a program that can start children | `EPERM` | children have no handler |

Two cases end the program without the line:

- The thread has `SIGSYS` blocked. The kernel then cannot run the handler and ends the process
  with the signal's default action (`SIGSYS`, "Bad system call" in a shell). The C library's
  `fork` blocks every signal around its `clone`, so a refused `fork` ends this way; a raw
  `clone` gets the line. The C main thread blocks every signal while it waits (core/RUNTIME.md
  "The main thread"), but it makes no refused call there.
- Landlock refuses with `EACCES` from the system call; it has no way to signal. In the
  configurations above every call Landlock would refuse is refused by the filter first, with
  one exception: reading outside the resolver's directories with `net` and without `fs`.

## Landlock

Applied where `fs` or `net` is missing, before the system call filter (it needs `open`).

| | Without `fs` | Without `net` |
|---|---|---|
| handled | every file-system right the kernel's ABI has | TCP `bind` and `connect` (ABI 4); scope: abstract Unix sockets (ABI 6) |
| rules | none; with `net` the resolver's directories read-only; with `sysadmin` `/dev/net/tun` read-write | none |

Without all of `io`, `fs`, `net` the domain is also scoped for signals (ABI 6): no signal to a
process outside it.

| Landlock ABI | Linux | Used for | Without it |
|---|---|---|---|
| none | before 5.13, or built or booted without the LSM | | no path rules: with `net` and no `fs`, reading is not confined; elsewhere the system call filter refuses first, so nothing changes |
| 1 | 5.13 | execute, read, write, the make and remove rights | |
| 2 | 5.19 | `REFER` (rename and link across directories) | renames across directories are always denied by ABI 1, which is what is wanted here anyway |
| 3 | 6.2 | `TRUNCATE` | truncation by path is not covered by Landlock (the filter refuses `truncate` without `fs`) |
| 4 | 6.7 | TCP `bind` and `connect` | TCP is not covered by Landlock (the filter refuses `socket`, `bind`, `connect` without `net`) |
| 5 | 6.10 | `IOCTL_DEV` | ioctl on device files opened later is not covered by Landlock |
| 6 | 6.12 | scoping of abstract Unix sockets and signals | neither is covered by Landlock (the filter refuses `connect` and `kill`) |
| 7 and later | 6.15 | nothing more (audit logging flags) | |

The kernel is asked for its ABI and given only what that ABI knows. A program runs on any of
them, and on a kernel with no Landlock at all: tested on Linux 6.1 built without Landlock
(the development container) and on Fedora 44's 7.3.8, which reports ABI 11.

Landlock restricts the calling thread and what it starts. `ec_sandbox` runs before the runtime
starts a thread, so the whole program is covered, unless a C library's constructor started a
thread before `main`: such a thread gets the system call filter (it is installed with
`SECCOMP_FILTER_FLAG_TSYNC`) and not the Landlock domain.

`no_new_privs` is set first (an unprivileged process may not install a filter otherwise). It
is inherited and permanent.

## What it does not protect against

- **Anything inside the declared capabilities.** `fs` is the whole file system the user can
  reach, `net` is every address. A program that declares `fs` and has a bug that writes to the
  wrong file is not helped. There are no per-path or per-host rules (see "Future work").
- **`io`, `clock`, `threads`** are not confined at all (above).
- **Descriptors the program already has.** Whatever was inherited or opened can be read,
  written, duplicated and polled by any code in the process. A program without `fs` that was
  started with a file on descriptor 3 can use it.
- **Memory.** Everything shares one address space. Unmanaged code can read every secret in the
  process, corrupt Eider values, and make Eider code that does hold a capability act for it.
  The sandbox bounds what the process can ask of the kernel, not who inside it asks.
- **File metadata.** `newfstatat` and `statx` with `AT_EMPTY_PATH` are how the C library
  spells `fstat`, and the kernel still follows a path given next to that flag: without `fs` a
  caller can learn whether a path exists and its size, owner and times, not its contents.
- **With unmanaged code: system calls the table does not list.** System V IPC, POSIX message
  queues, `memfd_create`, `mlock`, scheduling and priority calls, and any call a newer kernel
  adds are let through. Message queues and shared memory are a way to talk to another process
  on the machine without `net`.
- **Executable memory.** `mmap` and `mprotect` with `PROT_EXEC` are allowed (the resolver loads
  NSS modules). The sandbox does not stop injected code from running, only from making the
  refused calls.
- **Without Landlock, `net` without `fs` reads any file** (above), and `sysadmin` without `fs`
  opens any file.
- **Resource exhaustion.** Memory, threads, descriptors, CPU: no limits are set.
- **Child processes** (`io`, `fs`, `net`): unconfined apart from `sysadmin`.
- **The environment.** `EIDER_SANDBOX=off` turns it off; a program run by an untrusted
  launcher is not protected from the launcher.
- **Kernel bugs** reachable through the allowed calls, and side channels.
- **Other systems.** On macOS, the BSDs and other architectures `ec_sandbox` does nothing
  (`EIDER_SANDBOX=strict` refuses to start there, so a deployment can insist).
- **Sanitizer builds.** ASan's and TSan's runtimes make system calls of their own (LeakSanitizer
  stops the world with `ptrace`); `--sandbox` with `EIDER_CFLAGS=-fsanitize=...` is not
  supported and not tested.

## OpenBSD: `pledge` and `unveil` (design only)

Not implemented: there is no OpenBSD machine to run it on, and the core's OpenBSD support
(`EC_BSD`) is itself written and not exercised. The mapping would be:

| Capability | `pledge` promises |
|---|---|
| always | `stdio` (memory, descriptors that are open, pipes, clocks, signals to itself, threads: `__tfork` is under `stdio`) |
| `io` | `tty` (terminal ioctls on the standard streams) |
| `fs` | `rpath wpath cpath dpath fattr chown flock tmppath` |
| `net` | `inet unix dns` |
| `io`, `fs` and `net` | `proc exec` (and `id` is not given: no `setuid`) |
| `sysadmin` | no promise corresponds (`mount`, routing and interface ioctls are partly under `route`, `wroute`, `mcast`, mostly under nothing): a program with `sysadmin` would not be pledged |
| `clock`, `threads`, `ffi` | nothing |

Differences from Linux that the note should not hide:

- `dns` is exactly the Linux problem of "`net` without `fs`", solved by the kernel: the promise
  lets the resolver read its files and nothing else. No `unveil` is needed for it.
- `unveil` would only be useful with per-path capabilities, which Eider does not have. With
  `fs` the program sees everything, without `fs` `pledge` already forbids opening.
- A violation is `SIGABRT` that cannot be caught: the kernel logs the call's number, and the
  program cannot print which capability was missing. The `error` promise turns violations into
  `ENOSYS` returns instead, which is the other choice under "A refused call" and has the same
  drawbacks.
- `pledge` is dropped at `execve` unless `execpromises` are given, so children would be
  unconfined by default, where Linux children inherit. Passing the same promises as
  `execpromises` would match Linux.
- `pledge` is per process: the deny-list for unmanaged code has no equivalent and is not
  needed (promises are an allow-list of groups, and the groups are coarse enough for C
  libraries).

## Future work (from the issue's comment)

- **Per thread.** A seccomp filter and a Landlock domain belong to a thread, so a thread could
  be confined to less than the process: a pool whose jobs never need `fs`. Two things stand in
  the way. Tasks move between worker threads (docs/design/lightweight-tasks.md), so "the
  thread of this task" does not exist; it would have to be `task.spawn_thread`, a thread of
  its own, with the filter built from the capability set of the closure it runs, which the
  compiler knows. And threads share memory: a confined thread that is compromised can make an
  unconfined one act for it. Per-thread filters guard against mistakes, not against code
  execution.
- **Per package**, inside a process: compiling a risky C library to WebAssembly and running it
  in the process (the RLBox approach) gives it no system calls and no view of the program's
  memory, at a cost in speed and in what the library may do; memory protection keys (MPK) and
  CHERI capabilities are the hardware versions. This is the only kind of answer to "Memory"
  above, and it is a research item.
- **Split into processes** where isolation matters more than convenience: a parser of
  untrusted input in a child with `--sandbox` and only `io`, talking over a pipe. This works
  today, by hand.
- **Control-flow integrity** (clang's `-fsanitize=cfi`, shadow stacks) for the linked C code
  narrows what a memory bug can be turned into; it is independent of this note.
- **Finer file and network rules**: paths and hosts in `eider.toml`, mapped to Landlock rules
  and `unveil`. It needs a language-level notion first (a capability with an argument), or it
  is configuration that the compiler cannot check.
- **Resolver without `/etc`**: doing name resolution on a thread that keeps wider Landlock
  rights than the rest, which would remove the read access to `/etc` for programs with `net`.
- **macOS**: the sandbox profile language (`sandbox_init`) is deprecated and undocumented; no
  plan.

## To decide

1. Whether `--sandbox` becomes the default for `eiderc build` (and when). It changes
   behaviour: `no_new_privs`, no io_uring without `fs` and `net`, a program with unmanaged code
   that calls into a capability it never declared stops working.
2. Ending the program or returning an error ("A refused call"). Implemented: ending, with the
   exceptions listed.
3. Whether `ffi` should keep selecting the deny-list, or whether packages with unmanaged code
   should declare the extra system calls they need so that the allow-list can stay.
4. The resolver's directories for `net` without `fs`: all of `/etc` readable is the robust
   choice and a broad one.
5. Whether `EIDER_SANDBOX=off` should exist in release builds, or only `strict` and `report`.
6. The `sysadmin` group: it is a list of calls that need privilege anyway; whether `ptrace`,
   `bpf` and the module calls should be refused even with `sysadmin`.
7. A std API to ask what was applied (today only `ec_sandbox_state` in C, and
   `EIDER_SANDBOX=report`).
8. The `eider.toml` key: `sandbox = true` under `[package]`.

## Tests

- tests/core/sandbox_test.c (tests/core/run.sh): each case in a process of its own calls
  `ec_sandbox` with a capability set and then uses the core's functions. Only `io`: the
  runtime works on tasks and on threads, reading is `EACCES`, and creating a file, `mkdir`,
  removing, a socket, a netlink socket, `fork`, `clone`, `kill`, a `sysadmin` call, an
  unlisted call, an unlisted ioctl and a 32-bit system call each end the program with the
  right line. `io, fs`, `io, net`, `io, fs, net`, unmanaged code and `sysadmin`: what is
  declared works (files from tasks, TCP over loopback, a name lookup, a child process) and
  what is not is refused. `EIDER_SANDBOX=off`, `strict`, `report`; no call to `ec_sandbox`: no
  filter. The table's numbers are compared with `<sys/syscall.h>` at compile time for
  x86-64 and AArch64, glibc and musl.
- tests/sandbox/run.sh (scripts/test-compiler.sh): programs built with `--sandbox`. The same
  questions at the level of Eider, with unmanaged code reaching for a file and a socket; the
  manifest key; and every tests/std program must give its recorded output when built with
  `--sandbox`. That last leg is what keeps the base group honest when the core changes.
- Where a kernel refuses a seccomp filter both scripts skip the legs that need one and say so;
  the Landlock legs are skipped on a kernel without Landlock.

Run so far: x86-64 with glibc and musl on Linux 6.1 (no Landlock); x86-64 (musl for the C
test, glibc for the Eider programs) and AArch64 (musl, the C test, under `qemu-system-aarch64`)
on Linux 7.3.8 with Landlock. Not run: AArch64 with glibc, Eider programs on AArch64, kernels
with Landlock ABI 1 to 5, musl for Eider programs.
