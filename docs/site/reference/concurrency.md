# Concurrency

Eider programs run code in parallel in lightweight tasks. The language has one way to start
a task, `spawn`, and three built-in handle types: `Task[T]` (a running task and its
result), `Mutex[T]` (a value behind a lock) and `Chan[T]` (a queue). Tasks share data only
through these handles; everything else a task gets is its own value. That rules out data
races without a borrow checker: there is no way to name the same memory from two tasks
except through a lock or a queue.

Starting a task needs the `threads` [capability](capabilities.md). The handles' methods
need none.

## `spawn` and `Task[T]`

`spawn(f)` starts a new task that runs `f` and returns a `Task[T]` for it, where `T` is
`f`'s result type (it may be `()`). `f` must be a closure with no parameters (E0401 for one
that takes parameters or never returns, E0405 for anything but exactly one argument). The
closure is checked without an expected type, so a block body needs its result type written
(`|| -> i32 { ... }`, `|| -> () { ... }`; E0409 otherwise); an expression body is inferred
(`|| n * 2`).

The closure's captures are copied into it when it is created, as for every closure
([memory model](memory.md#closures-capture-snapshots)), and made unique before the thread
starts, so the new task shares no buffer with the spawning one.

`t.join()` waits for the task to finish and returns a copy of its result. It may be called
any number of times, from any thread holding the handle; each call gets its own copy. `Task`
has no other methods and no associated functions (E0115).

```eider
fn work(n: i32) -> i32 uses threads {
    let t = spawn(|| n * 2)
    t.join()
}

fn main() uses io, threads {
    let a = spawn(|| -> i32 {
        let mut s = 0
        for i in 0..10 { s += i }
        s
    })
    print(a.join())
    print(a.join())                    // joining again gives the result again
    print(work(21))
    let done = spawn(|| -> () { let x = 1 })
    done.join()
}
```

```output
45
45
42
```

```eider,compile_fail=E0201
fn main() {
    let t = spawn(|| 1)                // needs `uses threads`
}
```

A thread is joined when the last handle to its Task is dropped, so no thread outlives the
last handle to it, and `main` never returns with a spawned thread still running. Dropping
the last handle on the task's own thread traps (`cannot join a thread`).

## Tasks and threads

A task is a function running on a stack of its own (8 MiB of address space, of which only the
touched pages are memory: a task that is parked holds about 5 KiB). The runtime runs tasks on
a pool of worker threads (`EIDER_WORKERS`, default the number of CPUs the process may run on, at least 4), takes
tasks from one worker's queue for another that has none, and parks a task that has to wait:
`Chan.recv` (and so `Lock`, `select`, groups, pools), `join`, sleeping and waiting for a
descriptor (`std/fd`, `std/stream`) switch back to the worker, which runs another task. The
program doesn't say so anywhere: any function may block, nothing is coloured, and a
process holds a hundred thousand tasks where it held a few thousand threads.

What the program still has to know:

- A task is not preempted. One that computes for a long time, or blocks in a system call
  (`read` on a blocking descriptor, a C library), keeps its worker; when every worker has
  been stuck for 10 ms with tasks waiting, the runtime starts another, until there are
  `EIDER_WORKERS_MAX` of them (default 256, which is also the most it can be; never fewer than
  `EIDER_WORKERS`). At the cap no thread is added: tasks that are ready wait until a blocked
  worker returns. Workers that were added stay and sleep when idle. Prefer waits that park
  (`fd.wait_ready`, non-blocking descriptors) to blocking system calls.
- `task.spawn_thread(f)` (std/task) is `spawn(f)` on an OS thread of its own: for a call that
  blocks in a C library, for C state in thread-locals (a task may continue on another thread
  after a wait), for a long computation. It returns a `Task[T]` like `spawn`; a wait inside it
  blocks that thread, and a task that joins it parks. Each call is one more thread, and only
  the system bounds them.
- Reading and writing a file parks the task on Linux when it has to wait, where the kernel has io_uring and lets
  the program use it: `fs.read`, `fs.write`, `fs.append`, `fs.read_range`, `fd.read_at`,
  `fd.write_at`, `fd.sync`. Elsewhere, and with `EIDER_IO_URING=off`, these are blocking
  system calls as above. Sequential `fd.read` and `fd.write` on a file, opening and `stat`
  always are.
- A task may not wait while it holds a `Mutex` (inside `Mutex.update`): that is a trap,
  `cannot wait while holding a Mutex`.
- The stack is fixed at spawn: 8 MiB of address space, `EIDER_TASK_STACK` bytes to change it
  (a smaller stack makes page tables smaller at 100,000 tasks). Overflowing it is the usual
  `stack overflow` trap, from the task's own guard page. Each stack is two mappings, so
  Linux's `vm.max_map_count` (65,530 by default on many systems) limits the live tasks of one
  process to about 32,000 until it is raised.
- `EIDER_TASK_MAX` (default 1,000,000) bounds the live tasks: `spawn` past it traps with
  `too many tasks`.
- `EIDER_TASKS=threads` makes `spawn` start an OS thread, as before (for debugging, and the
  only mode where the platform has no task support: tasks need Linux on x86-64 or AArch64
  (with glibc or musl), or Linux with glibc on another architecture).

## `Task.catch(f)`: containing a trap

A trap (arithmetic overflow, an index out of bounds, a division by zero, `panic`, out of
memory) ends the process with exit code 101, on whatever thread it happens. `Task.catch(f)`,
with `f` a closure that takes no parameters, runs `f` and returns a `Result[T, String]`: `Ok`
of its result, or `Err` of the trap's text (with the file and line). The thread goes on. It
needs no capability: it starts no thread (std/task has `catch`, and `spawn_caught`, which runs
the closure on a thread of its own, so `join` gives the outcome).

```eider
fn risky(n: i32) -> i32 {
    let big: i32 = 2147483647
    big + n
}

fn main() uses io {
    let bad = Task.catch(|| -> i32 { risky(1) })
    let good = Task.catch(|| -> i32 { risky(0) })
    print(bad.is_err())
    print(good.unwrap())
}
```

```output
true
2147483647
```

There is no unwinding. The call that trapped is abandoned where it stood: **what its frames owned
is not dropped** (the memory leaks, a `Drop` impl does not run, shared handles stay counted),
and the locks of the built-in `Mutex` they held are released, with the value as the closure
left it. A stack overflow, `env.exit`, and a trap with no `catch` around it still end the
process. Nothing is rolled back: state the closure changed before the trap stays changed.
The design and what is safe afterwards: [Concurrency guide](../guide/concurrency.md#containing-a-trap).

## `Mutex[T]`

A `Mutex[T]` holds one value of type `T` behind a lock. Copies of the handle share the same
Mutex.

| Call | Type | Does |
|---|---|---|
| `Mutex.new(v)` | `Mutex[T]` | a new Mutex holding `v` (moved in; `T` can't be `()`) |
| `m.get()` | `T` | locks, copies the value out, unlocks |
| `m.set(v)` | `()` | locks, replaces the value, unlocks; the old value is dropped after unlocking |
| `m.update(f)` | `()` | locks, replaces the value with `f(value)`, unlocks |
| `m.modify(f)` | `R` | locks, runs `f` on the value itself, unlocks, and returns `f`'s result |

`update` takes exactly one closure of type `fn(T) -> T` (E0405 otherwise); it runs under the
lock, so the read and the write are one atomic step. The closure receives the old value and
returns the new one, and `update` returns nothing to the caller. The parameter is read-only like any parameter: to change the old value, bind a `.copy()` of it (a copy-on-write share; the first write to it copies the buffer). Using the same Mutex inside its own
`update` closure traps (`cannot lock a mutex`) instead of deadlocking.

`modify` takes exactly one closure of type `fn(inout T) -> R`: it changes the value in place
under the lock (nothing is copied to hand it over) and whatever it returns is `modify`'s
result, so "change the state and tell me what happened" is one atomic step:
`let n = m.modify(|inout xs: List[i64]| -> usize { xs.push(4); xs.len() })`. The rules of
`update` apply: the closure must not use the same Mutex, and a task can't wait inside it. If a
trap inside the closure is contained (`Task.catch`), the lock is released and the value stays
as the closure left it, possibly half changed; `std/sync`'s `Lock[T]` poisons itself instead.

```eider
fn main() uses io, threads {
    let m = Mutex.new(0)
    let mut ts: List[Task[i32]] = List.new()
    for i in 0..4 {
        let mm = m                     // shares the Mutex
        ts.push(spawn(|| -> i32 {
            for j in 0..1000 { mm.update(|x| x + 1) }
            0
        }))
    }
    for t in ts { t.join() }
    print(m.get())

    let names: Mutex[List[String]] = Mutex.new(List.new())
    names.update(|l| -> List[String] {
        let mut l2 = l.copy()          // l is read-only; the copy shares its buffer
        l2.push(String.from("a"))
        l2
    })
    names.set(List.new())
    print(names.get().len())
}
```

```output
4000
0
```

```eider,trap
fn main() uses threads {
    let m = Mutex.new(1)
    m.update(|x| x + m.get())          // relocks m on the same thread
}
```

[`std/sync`](api:std/sync#Lock)'s `Lock[T]` is a lock whose closure also returns a result, for
read-modify-write operations that need to report something: `l.modify(|inout s: T| -> R
{ ... })` changes the value in place (nothing of it is copied), `l.with(|s: T| -> (T, R)
...)` builds a new value, `l.update(f)` and `l.get()` are as for a Mutex.

If a trap that is contained (`Task.catch`, a pool job, `spawn_caught`) ends one of those
closures, the Lock is *poisoned*: the value it had taken out is lost (the closure changed it in
place, so it cannot be restored soundly), and every later `get`, `modify`, `with` and `update`
traps at once with `sync.Lock is poisoned`, also in threads already waiting for it, rather than
waiting forever. `l.poisoned()` is true until `l.reset(v)` makes the Lock hold `v` again.

## `Chan[T]`

A `Chan[T]` is an unbounded FIFO queue shared by every copy of the handle: any number of
threads may send and receive. `Chan.new()` takes no arguments and needs its type from the
context (`let c: Chan[i32] = Chan.new()`; E0409 otherwise). `T` can't be `()` (E0111).

| Call | Type | Does |
|---|---|---|
| `Chan.new()` | `Chan[T]` | a new, empty, open channel |
| `c.send(v)` | `()` | queues `v` (moved in) and wakes a receiver; traps `send on a closed channel` if closed |
| `c.recv()` | `Option[T]` | waits for a value: `Some(v)` with the oldest one, or `None` once the channel is closed and empty |
| `c.try_recv()` | `Option[T]` | the oldest value if one is queued now, else `None`; never waits |
| `c.recv_timeout(ms)` | `Option[T]` | as `recv`, waiting at most `ms` milliseconds (an `i64`; 0 or less doesn't wait): `None` when nothing came in time, or the channel is closed and empty |
| `c.close()` | `()` | closes the channel; blocked receivers wake up |

Values still queued when the last handle goes are dropped.

```eider
fn main() uses io, threads {
    let c: Chan[i32] = Chan.new()
    let tx = c
    let p = spawn(|| -> () {
        for k in 0..5 { tx.send(k * k) }
        tx.close()
    })
    let mut sum = 0
    while let Some(v) = c.recv() {
        sum += v
    }
    p.join()
    print(sum)
}
```

```output
30
```

```eider,trap
fn main() {
    let c: Chan[i32] = Chan.new()
    c.close()
    c.send(1)
}
```

For bounded channels, deadlines on every blocking operation and `select` over channels,
timers and cancellation, use [`std/chan`](api:std/chan).

## Handles

`Task`, `Mutex` and `Chan` are handles: binding, passing, storing, capturing and sending one
gives another holder of the same thread, lock or queue, and the object is freed when the
last holder goes. They can be stored anywhere a value can (records, enums, Lists, `Option`,
`Box`, other channels), so a recursive type through a `Mutex` works.

Handles have no equality, order, hash or text: `==`, `<`, Map keys and `print` on them (or on
anything holding them) are E0401 / E0701. `Task` and `Chan` have no `Copy`, so `.copy()` on
them or on anything holding them is E0601; `Mutex[T]` has `Copy` when `T` does, and
`m.copy()` is a new Mutex holding a copy of the value (locked while it is read).
A `sync.Lock[T]` is a `Chan` inside, so a record that holds one (a shared `Metrics`, say)
has no `.copy()` either. To change one field of such a record, build it again from its parts,
which shares the handle on purpose: `fn with_port(self, p: i32) -> Options { Options(self.metrics, p) }`.

```eider,compile_fail=E0401
fn main() uses io, threads {
    let a = Mutex.new(1)
    let b = a
    print(a == b)
}
```

## Sendability

A value crosses to another thread in exactly these ways:

- captured by the closure given to `spawn` (moved into the new thread);
- `Mutex.new(v)`, `m.set(v)`, the result of an `update` closure, `c.send(v)` (moved in);
- `m.get()`, `t.join()`, `c.recv()` (an owned result for the receiving thread).

Heap buffers are shared copy-on-write with non-atomic counts, so every buffer such a value
reaches is made the value's own (copied if shared) as it crosses. A value captured by a
spawned closure, sent while still held, or handed out by `get` therefore crosses as an
independent value. A record with its own `Drop` stays one value with several holders, on
whatever threads they are: its `drop` runs once, when the last of them goes ([Drop](traits.md#drop)).

`Ref[T]` is the one type that can't cross ([memory model](memory.md#reft)): it is counted
without atomics and accessed without a lock. A `Task[T]`, `Mutex[T]` or `Chan[T]` whose `T`
holds a Ref anywhere, `Mutex.new` of such a value, a spawned closure returning one, and a
closure written at `spawn(...)` that captures one are [E0411](errors.md#e0411). A fn value's
type doesn't show its captures, so a closure stored in a variable first and spawned later is
checked when it crosses: it traps `a Ref can't be sent to another thread`.

```eider,compile_fail=E0411
type State = { hits: Ref[i32] }

fn main() uses threads {
    let m = Mutex.new(State(Ref.new(0)))
}
```

## Traps on other threads

A trap on any thread ends the whole process with exit code 101 and one report
([runtime](runtime.md#traps)). In test mode a trap on a spawned thread ends the test binary,
not just the test.

## WebAssembly

`eiderc build --wasm` targets a single thread: a program that uses `Task`, `Mutex`, `Chan`
or `spawn` is [E0806](errors.md#e0806) there.

## Library support

`std` builds structured concurrency on these primitives, on tasks:

- [`std/task`](api:std/task): cancellation tokens with deadlines, task groups that wait for
  all their children and cancel siblings on failure, a fixed worker pool;
- [`std/chan`](api:std/chan): bounded channels, deadlines, `select`;
- [`std/sync`](api:std/sync): `Lock[T]`, `RwLock[T]`, `Once`, `OnceCell[T]` and `Parker`;
- [`std/atomic`](api:std/atomic): 64-bit atomic integers with explicit memory orderings;
- [`std/event`](api:std/event): an event loop with timers over the OS poller.

> **Note:** tasks are stackful (decision C830): the stackless design of C4, with the compiler
> turning blocking functions into state machines, was set aside for the reasons in
> [docs/design/lightweight-tasks.md](../../design/lightweight-tasks.md). A `select` built into the
> language is still open.
