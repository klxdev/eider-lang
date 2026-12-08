# Soundness bugs

A **soundness bug** is a program in the safe subset (no `unsafe`, no package granted `ffi`) that the compiler
accepts and that has undefined behaviour or breaks a rule of `memory-safety.md`: an out-of-bounds access, a use
after free, a double free, a data race, a type confusion, a read of uninitialised memory. It does not matter whether
the cause is the checker, the backend, the C core or the standard library: the claim is about what a user can write.

## Reporting and triage

- A report that could be exploited in a deployed program goes through GitHub's private vulnerability reporting
  (`SECURITY.md`). Anything else: open an issue with the label **`soundness`**. Give the smallest program, the compiler version, and what you saw (a sanitizer
  report is ideal; `EIDER_CFLAGS="-fsanitize=address,undefined" eiderc run prog.ei`).
- Severity: **S0** memory corruption reachable from safe code without a trap; **S1** a data race, or a use after free
  that needs unusual input; **S2** a rule that is too weak but not (yet) exploitable; **S3** a program that is
  rejected although it is safe (a completeness bug: not soundness, but filed here to keep the corpus honest).
- An S0 or S1 fix is the next release's first item.

## What a fix must contain

1. The fix.
2. A regression test in `tests/safety/` (a program that must now be rejected in `fail/`, or whose behaviour is
   pinned in `run/`), named for the rule it concerns. If no rule covers it, add one to `memory-safety.md`.
3. A line under a **Soundness** heading of that release's section in `CHANGELOG.md`: what was wrong, the first
   version that had it if known, the fix.

## Evidence

Every release states the sanitizer legs that ran and, when the fuzzing budget exists (#246), how much fuzzing the
accepted-program corpus received and with what result. A release that skipped a sanitizer leg says which.

## Advisories

An S0 or S1 gets a GitHub security advisory on the repository when its fix is released: the affected versions
(the first one that had the bug, when it could be determined, up to the fixed one), the severity, the fix, and
the workaround if there is one. The advisory is drafted before the release and published with it. An S2 or S3 is
listed in the table below and in `CHANGELOG.md` only.

## Past soundness bugs

Every soundness bug found since the policy exists, and the ones found before it that the audit of #246 traced.
`Since` is the first version that had it, when known.

| Sev | Bug | Since | Fixed | Test |
|---|---|---|---|---|
| S0 | A task that waited (sleep, descriptor or parker wait, channel receive, join) while holding a `Mutex` was registered in the reactor, a channel queue or a joiner list before it trapped; a contained trap left a pointer into the abandoned stack frame (audit finding F1) | lightweight tasks | 0.7.9 | `tests/safety/run/s11_wait_holding_mutex.ei` |
| S0 | A use after free of task stacks in programs that start and end many tasks | 0.7.7 | 0.7.9 | `tests/run/threads.ei`, the sanitizer legs |
| S2 | The poller hand-over could be lost, stalling timers and descriptors (F2) | lightweight tasks | 0.7.9 | `tests/core/os_test.c` |
| S2 | `task_wait` grew its descriptor table to `fd + 64` entries for any `i32` (a 34 GB `realloc`) (F3) | lightweight tasks | 0.7.9 | `tests/core/os_test.c` |
| S3 | A thread-path deadline near `INT64_MAX` overflowed (F4); a forged atomic-cell handle freed a slot twice (F5); `argc + envc` overflowed a signed `int` in `ec_spawn_ex` and `ec_run_ex` | not determined | 0.7.9 | `tests/core/os_test.c` |
| S0 | A pointer reference into a shared List was not set again when `List.swap` un-shared the List, so it read freed memory (#250, found by the written soundness argument) | not determined | 0.8.1 | `tests/safety/run/s9_swap_shared_list.ei` |
| S0 | A place read earlier in a call (an argument or the receiver) was read through a pointer without a count, so a later argument that took `inout` of the same variable and grew it left it dangling (#251, found by the written soundness argument) | not determined | 0.8.1 | `tests/safety/run/s9_earlier_read_later_inout.ei` |
| S2 | A `let` of a scalar aliased the variable, so a later write showed through a live reference: the rule was too weak (#183; whether it was exploitable was not established) | not determined | 0.7.7 | `tests/safety/fail/s9_*` |
| S1 | When a task ended, its joiners were readied after the join lock was released; a joiner woken early (a pending wake-up from a wait with a deadline) could by then be in a second task's joiner list, and the late write to its link dropped the joiners behind it or touched a freed task (found by ThreadSanitizer in eider-http's server test, about once in 200 runs) | lightweight tasks | 0.10.0 | `tests/safety/run/s11_join_after_early_wake.ei` (also under TSan) |

The table is kept by the person who fixes a soundness bug (point 3 of "What a fix must contain").

## External review

The soundness argument (`soundness-argument.md`), the language specification (`language-semantics.md`) and the audit
brief (`audit-brief.md`) are written for a reviewer who did not write the checker. No strong safety claim is made
beyond `memory-safety.md` until that review has happened and its findings are in the table above.
