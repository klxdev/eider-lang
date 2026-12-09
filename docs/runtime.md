# The runtime layer (layer/runtime)

What a concurrent Eider program builds on, below and under the lightweight tasks of decisions C4 and C830: atomics,
a way for a thread to wait with a deadline, bounded channels and `select`, cancellation
tokens, task groups, a thread pool, and an event loop with timers. Everything is Eider in
std except four things in the C core, each one operation per function (core/ABI.md,
core/RUNTIME.md):

| Piece | Where | Why it is C |
|---|---|---|
| `ec_fd_wait` | core/eider_core.c (ABI "Readiness") | one `poll(2)` on one descriptor: how a thread blocks on its waker until a deadline; in a task it parks the task in the reactor ("Tasks") |
| tasks, workers, the reactor | core/eider_rt.c (RUNTIME "Tasks") | stacks, context switches and queues: what `spawn` is |
| atomic cells `ec_atomic_*` | core/eider_core.c (ABI "Atomic cells") | Eider can't name shared memory; the core owns the cells, Eider holds handles |
| `ei_atomic_*` | core/eider_rt.h (RUNTIME "Atomics") | the same operations for generated code (the compiler's built-in atomic type, next) |
| guarded thread stacks | core/eider_rt.c (RUNTIME "Stack overflow") | mappings, a guard and a fault handler on an alternate signal stack |
| the profiler (`--profile` builds only) | core/eider_prof.c (RUNTIME "Profiling"), `ec_prof` (ABI "Profiling") | a SIGPROF handler, per-thread timers and rings, allocation and wait hooks ("Profiler" below) |

The std modules, bottom up:

| Module | What | Capabilities |
|---|---|---|
| `std/time` | `Duration`, `Deadline` (and the clocks, sleeping) | `clock` where the clock is read |
| `std/atomic` | `Atomic`: shared 64-bit integers with orderings | none |
| `std/sync` | `Lock[T]` (state changed under a lock, with a result; poisoned by a contained trap in its closure, `poisoned()`/`reset(v)`), `Parker` (wait with a deadline, woken from any thread) | `io` for Parkers (a table entry of the core), `clock` for deadlines |
| `std/chan` | `Channel[T]` (bounded by default), `select` over channels, timers and tokens | `io, clock` to wait; `io` to wake |
| `std/task` | `Token` (cancellation and deadlines), `Group[T]` (structured task groups), `Pool` (worker threads) | `threads` to start threads; `io, clock` to wait |
| `std/event` | `Loop`: a poller, a waker and a timer heap | `io`, `clock` |
| `std/fd` | `wait_ready`, `read_by`: one descriptor with a deadline; `wait_ready2`: two descriptors at once; `wait_ready_or_unpark`: a descriptor or a `sync.Parker`'s unpark (one registration with the poller, where a second descriptor for the signal is two) | `io, clock` |
| `std/profile` | the profiler from inside the program: start, stop, reset, snapshots, labels ("Profiler") | `fs` to write a snapshot, `io, clock` to capture one |

Each function declares exactly the capabilities it reaches (C8.5): atomics and Locks need
none (they are memory, like the built-in Mutex), waiting needs `clock` (a deadline) and `io`
(a waker is a descriptor), starting a thread `threads`. Closures take the capabilities of the
function that writes them, so a job given to a pool can do what its author's function may.

## Deadlines, not timeouts (C5)

Every operation that can block takes a `time.Deadline`: a point on the monotonic clock, or
`time.never()`. A deadline, unlike a timeout, can be passed down a chain of calls unchanged,
so the whole chain shares one budget. `time.after(d)`, `time.after_ms(n)`, `time.now()` (don't
wait at all), `dl.expired()`, `dl.remaining()`, `dl.earlier(other)`, `dl.timeout_ns()` (what
is left, for a wait: what std gives the core) and `dl.timeout_ms()` (the same in whole
milliseconds, rounded up so a wait never ends early, for an interface that counts in them).
A wait ends at its deadline or after it, never before, as close as the kernel's timers come
("Event loop and timers"). `Duration` is nanoseconds: `time.millis(n)`,
`seconds`, `plus`/`minus` (saturating), `as_ms_ceil`. A token's deadline bounds a call with
`tok.bound(dl)`.

## Atomics (`std/atomic`)

```
let hits = atomic.new(0)
let h = hits                                  // copies name the same cell
spawn(|| -> i32 { h.add(1, atomic.Relaxed); 0 })
print(hits.load(atomic.Acquire))
hits.free()
```

`load`, `store`, `swap`, `add` and `sub` (checked: overflow traps, as `+` does),
`wrapping_add` (one hardware operation), `compare_exchange(expected, new) -> Result[i64,
i64]` (strong), `update(o, f)` (a compare-and-swap loop), `free`. Orderings are the enum
`atomic.Order`: `Relaxed`, `Acquire`, `Release`, `AcqRel`, `SeqCst`, as in C11; a load with
`Release`/`AcqRel` or a store with `Acquire`/`AcqRel` is a runtime error. Nothing blocks, so
nothing needs cancel-safety.

Why handles to core cells: the language shares state between threads only through its
handles (Task, Mutex, Chan); any other value that crosses to a thread is copied (C8.1, C8.4).
A record holding an atomic would arrive as a separate atomic. The cell lives in the core, so
the handle (an integer) can be copied freely and still name one cell. The cell has an owner
that every copy of the `Atomic` shares: a `Cell` record with a `Drop`, kept in a Mutex (the
language's handle with an atomic count of holders; it is never locked), so the cell is freed
when the last copy goes and there is no `free` to call or forget (C940, #51). A stale handle
can't corrupt memory: it ends the program with a runtime error (core/ABI.md "Atomic cells").

## Waiting: `Lock`, `RwLock`, `Once` and `Parker` (`std/sync`)

The built-in `Mutex[T]` can't express "change the state and tell me what happened" (`update`
returns nothing; `get` then `set` isn't atomic). `sync.Lock[T]` can: it is a channel that
always holds exactly one value (`Chan[Option[T]]`). Taking the lock receives the value;
`modify(f)` runs `f(inout value) -> result`, which changes the value in place, and sends it
back. `with(f)` (`f(value) -> (new value, result)`), `update(f)` (`f(value) -> new value`)
and `get()` (a copy) are kept for code that builds a new value. `modify_by(dl, f)` is
`modify` with a deadline for getting the lock: `Some(result)`, or `None` when another holder
still had the value at `dl` (the closure has not run). A Lock's closure may wait (that is
what sets it apart from the built-in Mutex), so a caller with a budget needs a way not to
wait behind it without bound; only the wait for the lock is bounded, a closure that runs
runs to its end.

```
let old = store.modify(|inout s: Kv| -> Option[List[u8]] {
    let old = s.vals.get(k)
    s.vals.insert(k, v)               // in place: nothing of s is copied
    old
})
```

**No copies** (decision C320, issue #90). A value that crosses to another thread is first
made unique: every buffer it reaches that is still shared is copied (C8.1: counts aren't
atomic). Arguments are borrows, and a variable passed to `send` is shared, not moved, so the
first Lock, which received the value into a variable, passed it to the closure and sent back
what the closure returned (sharing all of it with that variable), copied the whole guarded
value on every call: in eider-rpc's kvstore under load that was 52 M copy-on-write unshares
and 2.4 GiB copied in 4.5 s, half the CPU. Now the value sent back has exactly one holder:
`modify` keeps the received `Option` in a variable, the closure changes its payload in place,
and the send gets `o.take()`, which moves the Option out (C8.15). Making it unique then
visits each buffer once and copies none. What is still copied is what really is shared: a
part of the value that the result also holds (a key list returned by `keys()`, a String
returned by `get`: the result needs its own, since the two will be on different threads), a
captured value put into the state (the caller still has it), and in `with`/`update` whatever
the closure changes, since it gets a borrow (`let mut t = s.copy(); t.push(x)` copies what
it pushes to): use `modify` for changes. `with` and `update` still don't copy the value
itself: they drop their borrow before sending what the closure returned.

Measured on eider-rpc's examples/kvstore with eider-profiler's `record`-style build
(`--profile`) and eider-loadgen (8 threads, 4 s, 300 keys, `kv.put`, `kv.get`, `kv.keys`,
`GET /kv/:key`, `GET /health`), before and after this change and C321 (below), on the same
machine:

| | before | after |
|---|---|---|
| requests in 4 s | 89,865 | 220,293 (2.5x) |
| latency p50 / p99 | 371 / 850 us | 111 / 380 us |
| CPU per request | 157 us | 96 us |
| copy-on-write unshares in std/sync | 64.3 M, 2.9 GiB | 13.3 M, 566 MiB, all of them `kv.keys` results (one per key returned); `kv.get` about 1 per call |
| top site | `sync.Lock[kv.Kv].with` (44% of CPU) | `os.sock_send` (13.3%); `Lock.modify` 8% |

`sync.Parker` is a thread's or task's wake-up handle: a small object of the core (a generation-
checked handle to a permit, core/ABI.md "Parkers"; no descriptor, so 100,000 tasks can each wait
on one). `park(dl)` waits on it until another thread calls `unpark` or the deadline passes; an
unpark that came first is not lost. Every blocking structure here is a Lock whose state holds lists of the
Parkers waiting on it, with two rules (std/sync's module comment):

1. Wake under the lock, and leave every list (under its lock) before closing a Parker, so a
   closed Parker is never woken (a stale handle is refused by its generation, so a stray unpark
   would be harmless; the rule keeps the lists clean).
2. Check the state and register in one critical section; everything that changes the state
   wakes the list afterwards. No wake-up is lost.

A Parker is made only when an operation actually has to wait (the fast path makes no system
call), and closed when the operation ends.

`sync.RwLock[T]` (`sync.rwlock(v)`, `rwlock_of(v, readers)`) lets many readers or one
writer hold a value: `read(f)` with `f: fn(T) -> R`, `write(f)` with `f: fn(inout T) -> R`,
`update`, `get`, `set`. No value can be reached by two threads at once (counts are not
atomic, C8.1), so it keeps one replica per reader slot in a channel: a read takes a replica
out and copies nothing; a write collects them all, changes one in place and copies it into
the others. It is for small, read-mostly state with reads long enough to run side by side;
`Lock` is cheaper otherwise. Writers come first: a writer holds a turnstile token from the
moment it waits, so no new reader starts until it is done. A trap in a read closure leaves
the lock sound; a contained trap in a write closure poisons it (`poisoned()`, `reset(v)`).

`sync.Once` (`sync.once()`, `call_once(f)`) runs one closure once however many tasks ask;
the others wait, parked, until it has finished. A closure that traps under a `catch` has not
run: the next call runs its own. `sync.OnceCell[T]` (`get_or_init(f)`, `get`, `set`) is the
same for a value computed once; callers get copies.

## Channels and select (`std/chan`)

```
let jobs: chan.Channel[Job] = chan.bounded(64)    // chan.unbounded() only by name (C5)
match jobs.send(j, time.after_ms(100)) {
    chan.Sent => {}
    chan.Full(j) => ...                          // still full at the deadline: j is back
    chan.Rejected(j) => ...                      // closed
}
match jobs.recv(tok.deadline()) {
    chan.Value(j) => ...
    chan.Empty => ...                            // nothing by the deadline
    chan.Closed => ...                           // closed and drained
}
```

Also `try_send`, `try_recv` (no waiting), `close` (idempotent; wakes everyone), `len`,
`is_closed`. Any number of senders and receivers, FIFO. Values are moved into the queue (a
part the sender still shares is copied as it crosses, "Known limits"). A value sent before
`close` is still received.

`select(cases, dl) -> Option[U]` waits for the first ready case and returns what it
produces, or None at the deadline. Cases (`chan.Case[U]`) come from `ch.recv_case(f)` (ready
with `f(Some(v))`, or `f(None)` once closed and drained), `chan.timer_case(dl, u)`,
`tok.cancel_case(u)`, or by hand (a `poll` that takes the event or registers a Parker in one
critical section, a `leave`, and a time at which the case becomes ready by itself). Channels of
different element types meet in one select by mapping to a common type (an enum). When several
cases are ready the first one tried rotates, so none starves.

**Cancel-safety.** A send queues the value or hands it back; a receive takes one value or
none; a select takes exactly one case's event and leaves the others untouched. So each can be
abandoned at its deadline, or lose a select, without losing data. (This is the property
tokio documents case by case; here it holds for every operation.)

How: a channel is a built-in `Chan[T]` for the values and a `Lock` for the count, the
capacity, the closed flag and the waiting Parkers. A send reserves a place under the lock,
then moves the value into the queue; a receive reserves a value, then takes it. So the queue
is touched only for values already counted.

**Wake-ups** (decision C321). A new value wakes one waiting receiver and a freed place one
waiting sender, the longest-waiting first (each taken out of its list), and `close` wakes
everyone. No wake-up is lost, because a woken waiter that doesn't use what it was woken for
hands the wake-up on: one that reserves wakes the next waiter of its side while values
(places) are left, one that leaves (its deadline passed, or its select took another case)
wakes the next while values (places) are left, and one that finds nothing (another thread was
first) registers again. A select registers its cases once and leaves them once, when it
returns, so its own rounds hand nothing on. Waking every waiter of the side, as before,
was correct but made each value on a channel with n idle receivers cost n wake-ups and n
trips through its lock: a `task.Pool` of 16 workers ran 100,000 empty jobs in 2.9 s (7.8 s
of system time) and runs them in 1.6 s (3.9 s) now, and the herd is what kvstore's CPU went
to once its store stopped copying (22 s of CPU for 220 k requests with it, 14 s for 90 k
before either change).

## Tasks (`std/task`)

**Tokens.** `task.root()`, `root_until(dl)`; `tok.child()`, `child_until(dl)` (a child's
deadline is the earlier of its own and its parent's); `cancel()` (this token and every token
made from it, waking whoever waits; never upwards); `is_cancelled()` (cancelled, or past the
deadline), `reason()` (`"cancelled"` / `"deadline exceeded"`), `check()?`, `deadline()`,
`bound(dl)`, `wait(dl)`, `cancel_case(u)`, `detach(kid)`. Cancellation is cooperative: code
checks the token, or waits with its deadline or its case; nothing is interrupted from outside.
Deadlines need no timer thread: they are fixed when a token is made and every wait is bounded
by them.

**Groups** (structured concurrency). A child cannot outlive its group:

```
let mut g: task.Group[Reply] = task.group_until(tok, time.after_ms(500))
for b in backends { g.spawn(|t: task.Token| -> Result[Reply, String] { ask(b, t) }) }
let replies = g.wait()?          // every result in start order, or the first error
```

`spawn` starts a thread per child, `spawn_on(pool, f)` a pool job. Each child gets the group's
token; a child that is cancelled before it starts doesn't run (its result is the reason); the
first child to fail records its error and cancels the group, so its siblings see it. `wait`
waits for every child whatever happens (structured), then returns Ok(results) or Err(first
error) and detaches the group's token from its parent. Dropping a group without `wait` still
joins its threads (a Task's last drop joins it).

**A thread of its own.** `task.spawn_thread(f)` is `spawn(f)` on an OS thread of its own
(#180), for the code a task is wrong for: a call that blocks in the system or in a C library
(in a task it holds a scheduler thread for as long), C state in thread-locals (a task may
continue on another thread after any wait), a long computation that must not take a worker away
from the tasks. The result is a `Task[T]` like any other (`join`, the join at the last drop,
`catch` inside it, channels and locks shared with tasks); a wait inside `f` blocks the thread,
and a task that joins it parks. Every call is one more thread, bounded only by the system, so it
is for a few long-lived threads; work that blocks briefly and often is better as tasks, which
the starvation guard covers (below).

**Pool.** `task.pool(workers, queue)`; `submit(job, dl)` (Err if the queue stays full until
`dl`, or after shutdown: then the job never runs), `run(f, dl) -> Future[T]` with `fut.get(dl)`
(cancel-safe: giving up leaves the result for a later `get`) and `fut.result(dl)` (the same, but
`Ok(value)` or `Err(text of the trap)`), `size`, `queued`, `traps()`, `shutdown` (no new jobs;
the queued ones finish; waits for the workers). Back-pressure is the bounded queue. A pool
whose last copy goes without `shutdown` is shut down by that drop, the same way (the queue is
closed, the queued jobs run, the drop waits for the workers), as a group that is dropped
joins its children: nothing a program started is left waiting for work that cannot come, and
the program ends. The copies share an owner object whose `Drop` closes the queue; the worker
handles are dropped after it, and a Task's last drop joins. The one thing to avoid is letting
the last copy go inside one of the pool's own jobs (a job that captured the pool and outlives
every other copy): that worker would wait for itself, as with `shutdown` called from a job.

**Containing a trap** (decision C803; core/RUNTIME.md "Containing a trap"). A trap (overflow,
index out of bounds, division by zero, `panic`, `assert`, out of memory) ends the process
(exit 101) wherever it happens, except inside `Task.catch(f)` (std/task: `task.catch(f)`),
which returns `Err(text)` and lets the thread go on:

```
match task.catch(|| -> Response { handler(req) }) {
    Ok(resp) => resp
    Err(why) => internal_error(why)        // a 500; the worker serves the next request
}
```

`task.spawn_caught(f)` is that on a thread of its own (`join` gives the `Result`). A pool worker
catches each job's trap itself and goes on with the next job (`pool.traps()` keeps the first 64
texts); the `Future` of `pool.run` then holds `Err(text)` (`get` returns `None`: use `result`); a
group child that traps fails the group (`trapped: <text>`). The main thread's traps, outside a
`catch`, are as before.

*What is safe afterwards.* There is no unwinding: the call that trapped is abandoned where it
stood, so (1) what its frames owned is **not dropped**: the memory leaks (bounded by one call's
allocations), a `Drop` impl does not run (so a file descriptor held by a value in an abandoned
frame stays open: keep resources in the frame that calls `catch` and close them after it
returns), counts of shared handles stay up; (2) the locks of the built-in `Mutex` (and the
runtime's channel and task locks) that the abandoned frames held are released, and the value is
as the closure left it, which a trap in the middle of a multi-step update can leave logically
inconsistent; (3) a `sync.Lock` (std/sync, the lock under channels, groups and tokens) whose
`modify`, `with` or `update` closure trapped is **poisoned** (decision C903): the value it took
out is gone (the closure changed it in place, so it cannot be restored soundly), and every later
`get`, `modify`, `with` and `update` traps at once with `sync.Lock is poisoned ...`, also in
threads and tasks that were already waiting for it; none waits forever. `Lock.poisoned()` asks,
and `Lock.reset(v)` makes the Lock hold `v` again. A program that wants the old value to
survive a trap uses the built-in `Mutex` (below) or catches inside the closure; (4) a stack overflow, `env.exit` and a trap on a thread
with no `catch` around it end the process; (5) shared state the handler changed before the trap
(a Map in a `Mutex`, a counter) keeps those changes: the catch undoes nothing.

*How a Lock is poisoned.* `Lock[T]` is a channel holding one `Slot[T]` (`Poisoned | Full(T)`); `modify` receives it and tells the runtime (`ei_guard_enter`, core/RUNTIME.md "Lock-like channels"), which records the channel on the innermost `Task.catch` frame, and `ei_guard_leave` forgets it before the value is sent back. A trap contained by that frame sends the channel an all-zero element, which is `Poisoned` (the variant is declared first and carries nothing); a waiter blocked on the channel gets it at once, puts it back for the next user and traps. The same covers a Lock taken in a nested `modify` (each is recorded), a pool job, `spawn_caught`, a group child and a lightweight task that parked inside the closure and moved threads (the record is on the task's catch frame, not the thread). The other holders of state across a closure need nothing: the built-in `Mutex` keeps its value and releases its lock (above), `Chan` hands out values (a received value that a trapping frame had is lost, the channel is fine), and std has no RwLock or Once (a Once built on a Lock would inherit the poison). A leak per trap is
the price of not paying for unwinding on every call; a server that traps often is a server with
a bug to fix, and one that restarts workers has a better answer than leaking.

## Event loop and timers (`std/event`)

```
let mut lp = event.new()?
lp.watch(sock, poll.READ, 1)?
let t = lp.timer_after(time.seconds(5))
while running {
    for e in lp.poll(time.never())? {
        match e {
            event.Ready(token, ev) => ...
            event.Timer(id) => ...                // fires once
            event.Woken => ...                    // lp.wake() / poll.wake(lp.waker()) from another thread
        }
    }
}
```

A Loop belongs to one thread. Each `poll(dl)` round waits until a descriptor is ready, the
earliest timer is due, the loop is woken, or `dl` passes, and returns descriptor events, then
the due timers earliest first, then `Woken`. Timers are a binary min-heap keyed by (deadline,
id): add and fire O(log n), cancel O(1) (a cancelled timer is dropped when it reaches the
top). A timer fires at its deadline or after it, never early, as close as the kernel's
timers come: every wait of std (a Loop's round, a Parker, a descriptor wait, a channel
operation, a sleep) gives the core its timeout in nanoseconds, and the core waits in `ppoll`,
`epoll_pwait2` or `kevent`, or, in a task, on a reactor timer served by a worker in
`epoll_pwait2` (core/ABI.md "Readiness", core/RUNTIME.md "Tasks"). On Linux that is some tens
of microseconds late (the thread's timer slack, 50 us by default, and the time to get the
processor); tests/std/timer_fine.ei checks that waits of 100 to 400 us end within 500 us of
their deadline. Where it is coarser: a kernel before 5.11 or a seccomp filter without
`epoll_pwait2` (a Loop's round and a task's waits round up to the millisecond, as all waits
did before); a program all of whose workers are busy (the monitor serves the timers at its
2 ms tick); and the built-in channel's `recv_timeout(ms)`, which counts in milliseconds
(`Lock.modify_by` waits with it). Cancel-safe: a round consumes only what it returns (descriptors are
level-triggered unless watched with `poll.EDGE`; a due timer stays due).

## Profiler

`eiderc build|run|test <file.ei> --profile[=cpu,mem,conc]` builds the program with the
profiler: where its time goes (sampled), what it allocates and copies (counted), and where its
threads wait (timed). A bare `--profile` is all three. The program writes its profile when it
ends; the tool that reads it is eider-profiler (a separate repository, written in Eider:
`report`, `flame`, `folded`, `diff`, `record`; docs/site/tooling/profiler.md). Without the
flag nothing changes: the generated C is byte-identical to a build by a compiler without the
profiler, and the runtime is compiled without its profiling part (scripts/test-compiler.sh
"profile-off", tests/core/run.sh).

### What is recorded

| Kind | What | Where it comes from |
|---|---|---|
| `cpu` stacks | a sample of every thread's shadow stack at 99 Hz of CPU time (or wall time) | SIGPROF, per-thread timers |
| `alloc` sites | allocations and bytes per position, the live ones (heap snapshot, leaks at exit) | `ei_alloc`/`ei_free`/`ei_buf_grow` |
| `alloc` stacks | one stack per 512 KiB allocated (`EIDER_PROF_MEM_RATE`), weighted by the bytes | the same |
| `cow` sites and stacks | copy-on-write unshares: a shared String/List/Map/Box copied before a write, with the bytes copied | generated `uniq_` glue, `ei_str_unique`, `ei_str_cat` |
| `copy` sites | `.copy()` calls (and the size of what was copied) | generated code at each `.copy()` |
| `grow`, `rehash` sites | List growth and Map rehashes, with the new size | generated `push_`/`ins_` glue, `ei_str_cat` |
| `drop` sites | calls of a type's own `Drop` | generated `drop_` glue |
| `lock` sites and stacks | waits for a contended lock (built-in `Mutex`, and the runtime's locks under Chan and Task), in ns | `ei_mutex_lock` |
| `recv` sites and stacks | waits in `Chan.recv` (so `sync.Lock`, which is a one-value channel), in ns | `ei_chan_recv` |
| `ref` sites | Ref access conflicts (each one traps; the profile is still written) | `ei_ref_*_begin` |
| `spawn` sites, threads | spawns per position; each runtime thread's start and end | `ei_thread_start` |
| heap timeline | live and peak heap, allocations, threads, every 100 ms | the collector thread |
| labels | the (key, value) pairs std/profile set on the thread, on every stack | `std/profile.with_label` |

A position is a function and a line. Each Eider function that calls a function or loops
pushes a frame (its id and the line of its current call or allocation) on a per-thread shadow
stack when it starts and pops it on every return, so stacks are Eider names, files and lines,
portable, and need no frame pointers or unwinding. Straight-line code that calls nothing gets
no frame (as if the C compiler inlined it): its time and events count for its caller, at the
line of the call. Lines are set before the statements that call or allocate, so time in code
between calls counts at the line of the last call. The site of an allocation or a copy is the
innermost frame's position: the statement that allocates, in its function.

### Using it

| Environment | Meaning |
|---|---|
| `EIDER_PROF` | the profile file (default `eider.prof` in the working directory); `off` turns the profiler off at run time (no samples, no counts, no file) |
| `EIDER_PROF_HZ` | samples per second (default 99) |
| `EIDER_PROF_CLOCK` | `cpu` (default: CPU time; a thread that waits isn't sampled) or `wall` (every thread at that rate whether it runs or waits; on Linux a blocking system call can return early with EINTR when the sample arrives, which the core retries) |
| `EIDER_PROF_START` | `0`: start with sampling off, for `std/profile.start()` (counting is always on, so the live heap stays exact) |
| `EIDER_PROF_MEM_RATE` | bytes between allocation and copy-on-write stack samples (default 524288) |

The file is written at exit (also after a trap and after `env.exit`), on `SIGUSR2` (by the
collector thread, not in the signal handler), and whenever the program calls
`profile.snapshot(path)`. It is written aside and renamed, so a reader never sees half a file.

`std/profile` (in every program; it does nothing without `--profile`):

| Function | What |
|---|---|
| `enabled()`, `running()` | whether there is a profiler, whether it samples now |
| `start()`, `stop()` | sampling on and off |
| `reset()` | forget what was recorded so far (not the live heap) |
| `snapshot(path)` | write the profile now (`""`: the profile path) |
| `capture()` | the profile as bytes (written to a temporary file and read back) |
| `with_label(key, value, f)`, `with_label_bytes` | run `f` with a label added to the thread's labels |

eider-http has the service side (`http/profiling`): `label_routes(inout router)` runs every
route under the labels `method` and `route` (the pattern, `/kv/:key`), so a report or flame
graph can be split per endpoint, on any worker thread of the server's pool; eider-rpc's `jsonrpc` labels
each call with `rpc` (the method); and `mount(inout router, opts)` adds `GET
/debug/profile?seconds=N` (reset, sample for N seconds, answer the profile) and `GET
/debug/heap` (the profile as it is now: live heap by site), only when `opts.enabled`, only for
the local host unless `opts.remote`, 501 in a program built without `--profile`, 409 while a
recording runs. eider-rpc's examples/kvstore turns them on with `KVSTORE_PROFILING=1`.

### Profile format

Version 1, JSON lines (one object per line, UTF-8). The first line is the header; then records
whose `"t"` says what they are, in this order: `file`, `fn`, `label`, `thread`, `stack`,
`site`, `heap`, `summary`. A reader ignores record kinds and fields it doesn't know; a header
with a higher `eider_prof` is a format it can't read. Times are nanoseconds from the start of
the profile (or its last reset), sizes bytes.

| Record | Fields |
|---|---|
| header | `eider_prof` (1), `program` (the entry file), `pid`, `reason` (`exit`, `signal`, `snapshot`), `what` (`cpu,mem,conc`), `clock` (`cpu`/`wall`), `hz`, `period_ns`, `mem_rate`, `duration_ns`, `running`, `clean_exit` (main returned normally: what is live is a leak) |
| `file` | `id`, `path` (as trap messages name files: `std/bytes.ei`, `json/json.ei`, the entry's path) |
| `fn` | `id` (from 1), `name` (the compiler's: `bytes__0std__append`; `module.name` for people), `file` |
| `label` | `id` (from 1), `parent` (0: none), `key`, `value`: a label set is a node and its ancestors |
| `thread` | `id`, `start_ns`, `end_ns` (-1: still running), `samples`, `dropped` (a full ring) |
| `stack` | `kind` (`cpu`, `alloc`, `cow`, `lock`, `recv`), `label`, `n` (samples or events), `w` (ns of CPU or wait, or bytes), `frames`: `[[fn, line], ...]` outermost first; fn 4294967295 first means the stack was deeper than 128 frames and only the innermost are kept; fn 0 is "no Eider frame" |
| `site` | `kind` (`alloc`, `cow`, `copy`, `grow`, `rehash`, `drop`, `lock`, `recv`, `ref`, `spawn`), `fn`, `line`, `n`, `w` (bytes; ns for `lock`/`recv`), and for `alloc` `live_n`, `live_w` |
| `heap` | `ns`, `live`, `peak`, `allocs`, `threads` |
| `summary` | `samples`, `dropped`, `stacks_lost`, `sites_lost` (tables full), `allocs`, `alloc_bytes`, `frees`, `live`, `live_n`, `peak`, `threads_started`, `threads_exited` |

### How it works

| Piece | Where | Why |
|---|---|---|
| shadow stack: `ei_prof_enter`/`leave` (calls), `ei_pf->line = N` (a volatile float store) | the calls in core/eider_prof.c, out of line; the stores in generated code | portable stacks with Eider names and lines; volatile float stores (alias nothing the program has); the calls so that generated code keeps no thread-local address across a task's park, and the frame lives in the task's own array (C894) |
| signal handler, per-thread rings | core/eider_prof.c | async-signal-safe: atomics and plain stores only; one ring per thread (single producer: the handler on that thread; single consumer: the collector) |
| per-thread timers | core/eider_prof.c | Linux: `timer_create` on the thread's CPU clock (or the monotonic clock) with `SIGEV_THREAD_ID`, so each thread is sampled for its own time; elsewhere one `ITIMER_PROF`, whose SIGPROF lands on a running thread |
| collector thread | core/eider_prof.c | drains the rings every 20 ms into the stack table, samples the heap every 100 ms, writes the file on SIGUSR2; it blocks every signal |
| stack table | core/eider_prof.c | aggregated stacks (one entry per distinct stack, kind and label), under a mutex never taken in a signal handler |
| site table | core/eider_prof.c | 65,536 (kind, fn, line) counters, lock-free (a CAS claims a slot), relaxed atomic counts |
| allocation prefix | core/eider_prof.c | 16 bytes before each block (its site and size), so a free knows what it frees: live heap per site, peak, leaks |
| control | `ec_prof` in core/eider_core.c (ABI "Profiling"), core/prof.ei, std/profile | the profiler registers itself with the core at start; without it every call is -ENOSYS |
| analysis | eider-profiler (Eider) | names, self/total, labels, flame graphs and diffs are not the runtime's business |

### Overhead

Measured 2026-10-31 (16 cores, gcc -O2) on eiderc itself (`emit-c compiler/main.ei`, 22.5k
lines of Eider: the worst case, very many small functions; median of 9 runs) and on
eider-rpc's examples/kvstore under eider-loadgen (8 keep-alive connections, a mix of JSON-RPC and GET
requests, 4 s, three runs each, mean):

| Program | Build | Result | Cost |
|---|---|---|---|
| eiderc `emit-c` | plain | 213 ms | |
| | `--profile=cpu` | 307 ms; 306 ms with sampling off (`EIDER_PROF_START=0`) | +44%, of which sampling at 99 Hz < 1% |
| | `--profile=cpu,mem` and `--profile` | 367 ms | +72% (2.1 M allocations, 1.7 M `.copy()`, 2.1 M growths counted) |
| | `--profile`, `EIDER_PROF=off` | 291 ms | +37% (the shadow stack alone) |
| kvstore | plain | 22,080 req/s; p50 408 us, p99 888 us | |
| | `--profile=cpu` | 21,290 req/s; p50 434 us, p99 938 us | -3.6% throughput |
| | `--profile=cpu,mem` | 14,300 req/s; p50 657 us | -35% (16 M allocations a second: ~1,600 per request, see below) |
| | `--profile` | 13,980 req/s; p50 668 us | -37% |

So `--profile=cpu` (and `cpu,conc`) is the setting to leave on in a service; `mem` counts
every allocation and copy exactly, and costs in proportion to how many there are (kvstore
allocated ~1,600 blocks per request because its store was copied on every call: the
profile's own top finding, fixed by C320, "No copies" above; these numbers are from before). Memory: 16 bytes per live block (with `mem`), per thread a 4 KiB shadow
stack, a 132 KiB sample ring (with `cpu`) and a 40 KiB counting cache (with `mem` or `conc`),
and per process a 2.6 MiB site table plus the stack table (about 0.5 KiB per distinct stack).

The cost is the shadow stack, not the sampling: a frame push and pop per call and a store per
call statement, plus with `mem` a 16-byte prefix and a few relaxed atomic adds per allocation
(and a contended cache line on the global live-heap counter when many threads allocate). The
signal handler copies at most 128 frames 99 times a second per busy thread, and the collector
wakes 50 times a second. A service that does I/O pays little; a compiler-like program of tiny
calls pays most. `EIDER_PROF=off` leaves only the shadow stack.

## Sandbox (opt-in, #84)

`eiderc build|run --sandbox <file.ei>` (or `sandbox = true` under `[package]` in the entry
package's `eider.toml`; `--no-sandbox` overrides it) makes the generated `main` confine the
process to the capabilities the Eider `main` declares, before the runtime starts: a seccomp
filter for system calls, and Landlock rules for the file system and TCP where `fs` or `net`
is missing. Linux on x86-64 and AArch64; elsewhere the flag is accepted and nothing is
applied. Without the flag nothing changes: the call is not emitted and `EIDER_SANDBOX` is not
read. Not with `test`, `--lib`, `--wasm` or `--profile`.

What the runtime needs is allowed whatever `main` declares: memory, threads (the Eider main
thread, workers, the monitor), futex, epoll, signals, timers, reading and writing descriptors
that are open, exit. So `io`, `clock` and `threads` are not enforced; `fs`, `net`, starting
processes (`io`, `fs` and `net` together) and `sysadmin` are. A refused call ends the program
with `eider: runtime error: sandbox: system call socket needs capability `net`, which `main`
does not declare` and exit 101. Two things change for a sandboxed program that stays inside
its capabilities:

- io_uring is used only with both `fs` and `net` (a ring's operations pass no filter);
  otherwise a task's file operations are the blocking calls, as with `EIDER_IO_URING=off`.
- `no_new_privs` is set: a set-user-ID program started as a child runs without its extra
  privileges.

A program with unmanaged code outside core and std (`ffi` granted to a package, a linked C
library), or one that can start children, is confined more coarsely.
`EIDER_SANDBOX=off` turns the sandbox off at run time, `strict` refuses to start when the
kernel lacks a layer (Landlock, mostly), `report` prints what was applied. The mapping, the
kernel versions and what the sandbox does not protect against:
docs/design/runtime-sandbox.md. Tests: tests/core/sandbox_test.c, tests/sandbox/run.sh.

## Design choices (for review)

| Choice | Why | Alternatives |
|---|---|---|
| Atomics for Eider as handles to core-owned cells, freed explicitly | the language has no shared memory outside its handles, and a copied record would be a second atomic; handles are safe (generation-checked, cells never freed) and need no compiler change | a built-in `Atomic` handle type (the next step: reference-counted, no `free`); atomics on Mutex (not atomics) |
| Checked `add`/`sub` by compare-and-swap; `wrapping_add` separately | Eider arithmetic traps on overflow; hardware fetch-add wraps | wrapping only (Rust's choice) |
| A thread waits on an OS waker with `poll(2)` (a per-thread eventfd), not a condition variable; a task parks in the scheduler (C836). The Parker itself is a core object, not a descriptor | the waker already exists (ABI "Readiness"), works with a deadline on the monotonic clock, and lets a thread wait for a descriptor and a Parker in one `poll` (`ec_fd_wait_ev`) | `pthread_cond_timedwait` in the runtime with a per-thread condvar (needs thread-locals or a new handle type) |
| `Lock[T]` as a one-value channel of `Slot[T]` (`Poisoned | Full(T)`; an `Option[T]` before C903), changed in place by `modify(f: fn(inout T) -> R)`, the value sent back with no other holder (C320) | atomic read-modify-write of any state with a result, copying none of it, on the existing seed (std/sync builds with the seed and with eiderc) | `Mutex.update(fn(inout T) -> R)` making the closure's captures and its result unique instead of the value (O(1) for any value, not one visit per buffer; a compiler change, so std could use it only after a seed regeneration, and a captured Ref would have to trap); a runtime primitive (the core can't walk Eider values); handing the value over without making it unique (unsound: the result and the captures may share its buffers) |
| Wake one waiter of a channel side per value or place, handed on by a woken waiter that doesn't use it (C321) | n idle receivers cost one wake-up per value, not n; correct with select and deadlines because every way out of a wait that doesn't take hands the wake-up on | wake every waiter (correct, simpler, a thundering herd: what it was until C321) |
| Bounded channels need capacity >= 1 | rendezvous channels need a different protocol | capacity 0 later |
| Deadlines fixed in tokens at creation, no timer thread | every wait is bounded by the token's deadline anyway | a timer thread cancelling tokens |
| Pool: one shared bounded queue | simplest correct back-pressure | per-worker deques with stealing (the scheduler under it has them now; the Pool is still one queue) |
| Thread stacks: 8 MiB + 64 KiB guard + 64 KiB alternate stack, mapped by the runtime | an exact guard range lets the handler tell an overflow from any other fault, and a guard larger than a page catches big frames | `pthread_attr_setguardsize` (bounds need the non-POSIX `pthread_getattr_np`) |
| Overflow handler flushes stdout with `ftrylockfile` | a trap flushes `print` output; trylock never waits in a handler | no flush (output before the overflow lost) |

## Tasks (decision C830, #14)

`spawn` starts a task (docs/design/lightweight-tasks.md): a function on a guarded stack of its
own, run by `EIDER_WORKERS` worker threads that take tasks from one another. The library of
this page did not change: `Parker.park` is `ec_parker_park`, `Chan.recv` is the
runtime's, `Task.join` the runtime's, `time.sleep` is `ec_sleep_ns`; in a task each of them parks
the task, so `Lock`, channels, `select`, tokens, groups and `Pool` (whose workers are tasks now)
run on tasks as they were written. core/RUNTIME.md "Tasks" has the contract.

Behaviour that differs from threads: a task is not preempted (a loop that never waits holds
its worker; a blocking system call too, which the starvation guard answers by starting another
worker after 10 ms, up to `EIDER_WORKERS_MAX` threads: 256 unless set lower, and at least
`EIDER_WORKERS`; at the cap, queued tasks wait for a blocked worker to return, and the workers
that were added stay; `task.spawn_thread` gives such code a thread of its own instead); a child spawned by a task runs on the spawner's worker when the spawner
waits for it, and is handed to an idle worker within about 2 ms when it does not; a task cannot wait inside `Mutex.update`; `EIDER_TASKS=threads` restores
one OS thread per `spawn`.

File I/O in a task (#41): on Linux `fs.read`, `fs.write`, `fs.append` (and the `_mode` forms),
`fs.read_range`, `fd.read_at`, `fd.write_at`, `fd.sync` and `fd.sync_data` park the task on
io_uring instead of blocking its worker when they have to wait; a read of data the kernel
has in memory and a write that only copies into the kernel's memory do not park at all. Where the kernel has no io_uring or forbids it (an old kernel, a seccomp filter,
many containers) they are the system calls they were, without a message; `EIDER_IO_URING=off`
chooses that. core/ABI.md "Async file I/O" has the contract; "Known limits" below what is not
covered.

### Tasks: measured

Linux 7.2, 16 CPUs, gcc -O2, `tests/bench/scale/tasks_scale.ei` (`TASKS=n`, run
`scripts/task-bench.sh`) and `tests/bench/tasks.ei`:

| | threads (`EIDER_TASKS=threads`) | tasks |
|---|---|---|
| `tests/bench/tasks.ei` (20,000 spawn+join, 20,000 ping-pongs, 50,000 fan-in sends, 2,000 sleepers) | 863 ms (1.1 s of system time) | 340 ms (0.5 s) |
| spawn + join, stacks cached | 40 us | 1.4 to 7 us (more workers, more contention on the spawner's wake-ups) |
| spawn, cold (a stack mapping each) | 30 us | 10 to 16 us |
| tasks blocked on a channel | 1,500: 9 KiB of memory each; 5,000: `cannot create a thread` | 100,000: 4.6 KiB each (a page of stack and the record), 450 MiB |
| release and join of 100,000 | | 10 to 12 us each (most of it unmapping the stacks past the cache of 4,096) |
| echo server, 1,000 connections, 50 round trips each (tests/bench/scale/echo.ei) | 216,000 round trips/s | 190,000 (one reactor thread: 57,000; eight: see C835) |
| echo server, 10,000 connections | `cannot create a thread` | 146,000 round trips/s |
| idle connections, one task each parked on its socket (`scripts/idle-bench.sh N`, tests/bench/scale/idle_server.ei) | `cannot create a thread` far below 10,000 | 100,000: 459 MiB resident (4.8 KB each, 2 mappings each), 262,074 reached in 111 s: 1.2 GiB, 524,252 mappings; the system as a whole (sockets included) falls by 14.6 KB per connection |
| the compiler's own `emit-llvm` run (`bench.sh` self) | 375 ms | 377 ms (interleaved, 9 runs each; the compiler does not spawn) |

The idle-connection run asked for 500,000 and stalled at 262,074 descriptors. The limit was the
kernel's connection-tracking table, not the runtime (#185): where a firewall rule tracks
connections (Docker and most distributions' firewalls add one), every connection holds an entry,
loopback included, and at `net.netfilter.nf_conntrack_max` (262,144 by default on a machine of
that size) the kernel drops the next SYN silently. Measured on Fedora 44, 8 CPUs, 0.10.2: with
no tracking, 300,000 connections open in 9 s (1,393 MiB resident, 4.9 KB each, 15.3 KB each for
the system as a whole); with one `ct state` rule loaded and the default maximum, the same run
stops at 262,144 tracked connections. `scripts/idle-bench.sh` prints the table's size with the
other limits and names it when a stall fills it. A server that must hold more connections than
that raises `nf_conntrack_max` or exempts its traffic from tracking (`notrack`). The per task cost is flat from 20,000 to 300,000, and the
kernel's socket memory is about two thirds of the system's cost per connection, so a stackless
transform (M4) would save at most a third of the memory of a million idle connections.

**Spawn after #181** (stacks in slabs, a slot per worker, one wake-up in flight at a time; core/RUNTIME.md
"Tasks"). Another machine than the table above: Linux 6.1, 4 CPUs, gcc 16 -O2, shared with other work,
so the figures move by 10% between runs; ranges over five runs each, before and after on the same
machine. `tasks_scale.ei` spawns from the main thread; the last two rows spawn from a task (a C
program on the runtime: 100,000 tasks, batches of 1,000, then single spawn and join pairs).

| | before | after |
|---|---|---|
| spawn, cold, 100,000 tasks (`tasks_scale.ei`), 4 workers | 10.4 to 10.9 us | 9.8 to 9.9 us |
| the same, `EIDER_WORKERS=16` | 10.9 to 16.6 us | 9.9 to 12.1 us |
| release and join of 100,000, 4 workers | 12.2 to 13.0 us each | 5.6 to 5.7 us |
| the same, 16 workers | 13.2 to 13.5 us | 5.9 to 7.2 us |
| spawn + join, warm, batches of 1,000 from the main thread, 4 workers | 3.0 to 3.2 us | 1.1 to 1.7 us |
| the same, 16 workers | 3.4 to 4.3 us | 0.9 to 2.0 us |
| spawn + join, warm, batches of 1,000 from a task, 4 / 16 workers | 2.9 to 3.4 / 3.0 to 5.2 us | 1.9 to 2.2 / 1.5 to 2.7 us |
| one spawn and its join, from a task, 4 / 16 workers | 3.3 to 4.5 / 4.9 to 8.0 us | 0.37 to 0.55 / 0.44 to 0.66 us |
| `tests/bench/tasks.ei` | 294 to 405 ms | 258 to 284 ms |
| memory per blocked task | 4,747 bytes | 4,766 bytes |

A cold spawn is still an `mprotect` (2.4 us on this machine) and the first fault of the stack
(2.7 us); the slab removed the `mmap` (about 1 us). A spawner that does not wait for its child
has it started on another worker up to about 2 ms later than before, once (core/RUNTIME.md).

The echo server is slower than threads at 1,000 connections because every wake-up passes
through a reactor thread and a worker (two hand-offs where a blocked thread has one); a worker
that polls itself when idle, as Go's does, is the remedy; it is built (#175) and the echo numbers above predate it. The kvstore and
Pool numbers above come from threads; the Pool is the same code on tasks now.

## Next (needs the compiler)

1. **A built-in `Atomic` handle type** (like `Mutex[i64]`: `ei_rc` + `ei_atomic_i64`, glue
   generated, methods `load`/`store`/`swap`/`add`/`compare_exchange` lowered to the inline
   `ei_atomic_*`). What it was wanted for is done without it (C940, #51): an `Atomic` frees
   its cell when its last copy goes and has no `free`. What a built-in type would still add:
   no core cell table (one allocation instead of a cell and a handle object) and inline
   operations instead of a call into the core.
2. ~~**The main thread's stack**~~ (done, C305, #80): generated `main` is
   `return ei_main(ei_main_body);`, which runs the Eider `main` (or the test driver) on a
   guarded runtime thread, so an overflow there is a `stack overflow` trap too
   (core/RUNTIME.md "Stack overflow").
3. ~~**Stackless tasks (C4).**~~ Done as stackful tasks (C830, "Tasks" above). Still open:
   a kqueue reactor (`Parker` is a core object, `Loop` runs on the reactor and cancellation
   reaches descriptor waits: M3, C840 to C843). A pool job that waits for other
   jobs of the same pool can still exhaust the pool's own workers (they are tasks now, so
   only the pool's size, not the machine's thread limit, bounds it).
4. ~~`Chan.try_recv`, a timed `recv`, and a Mutex closure that returns a value~~ (done, #52,
   C939): `Chan.try_recv()`, `Chan.recv_timeout(ms)` and `Mutex.modify(f: fn(inout T) -> R)`
   are built in. std/chan and std/sync keep their shape: a `Channel` is bounded and selectable,
   which needs the counted state whatever the queue offers, and a `Lock` poisons itself after
   a contained trap and lets its closure wait, neither of which a Mutex does.

## Known limits

- A contained trap leaks what its frames owned and does not run their drops (above).

- The last copy of a `Pool` must not be dropped inside one of the pool's own jobs: the drop
  shuts the pool down and waits for its workers ("Tasks", Pool), and that worker would wait
  for itself: its task stays parked until the program ends (which it still does); with
  `EIDER_TASKS=threads` a thread's join of itself is refused, the trap `cannot join a thread`. Dropping a running pool anywhere else is a shutdown.
- `Lock.modify_by(dl, f)` bounds the wait for the lock, not the closure, and can give up as
  much as a millisecond after `dl` (it waits with the built-in channel's `recv_timeout`,
  which counts in milliseconds). `with`, `update` and `get` have no deadline.
- File I/O that still blocks a worker in a task (the starvation guard starts another after
  10 ms): `fd.read`, `fd.write` and `fd.write_all` on a file, so `stream.Fd` and `io` on
  files too (they use the descriptor's position, which a request through io_uring does not
  serialize as `read(2)` and `write(2)` do); opening, `stat`, listing and the other metadata
  calls; everything on a system other than Linux. A file operation has no deadline and is
  not a cancellation point, in a task or in a thread.
- A write from a task parks only when it would wait. `fd.write_at`, `fs.write` and
  `fs.append` first try the write that does not wait (`pwritev2` with `RWF_NOWAIT`) and go
  through io_uring when the kernel says it would (the page is not in memory, writeback is
  throttled) and on a descriptor opened to write through to the disk (`O_SYNC`,
  `O_DIRECT`). A file system that cannot say whether a buffered write would wait (ext4 on
  Linux 6.1 answers `EOPNOTSUPP`; XFS and btrfs can say) gets the system call, so there a
  buffered write that does wait blocks its worker, as it did. The reason is the cost: a
  buffered write through the ring on such a file system is handed to a kernel worker
  thread. Measured on ext4, Linux 6.1, 4 CPUs, 8 tasks each doing 5,000 times a 4 KiB
  `write_at` and `read_at`: 9 us a pair with every write through the ring, 3.1 us with this
  rule, 2.7 us with `EIDER_IO_URING=off`.
- `fd.sync` through io_uring takes about a fifth longer than the system call when several
  tasks sync at once (4 tasks, 300 times an 8 byte write and a sync each, ext4: 65 us a
  sync against 54 us with `EIDER_IO_URING=off`, medians of 10 runs; the completion passes
  through one more thread), and leaves the workers free meanwhile. On a file system that
  keeps nothing in memory (9p without a cache) every read goes through the ring: 12 us
  against 7 us a pair in the measurement above.
- A Lock call visits every buffer of the value once (to make it unique before it is sent
  back; it copies none): O(size of the value) pointer checks, no copying ("Next" 4).
- A value given to `Channel.send` (or `Pool.submit`) is a borrow, so the parts the caller
  still shares are copied when it crosses (a job closure's captures, for instance); moving a
  caller's temporary needs the compiler.
- Each wait makes one Parker (a table entry, no descriptor) for its duration, and a woken waiter
  that finds nothing (another thread was first) waits again.
- Timers and deadlines are as fine as the kernel's timers (tens of microseconds on Linux),
  except where "Event loop and timers" says: a kernel without `epoll_pwait2`, a program with
  no idle worker (2 ms), and `Chan.recv_timeout(ms)`.
