# Security and soundness reports

Eider claims that a program in the safe subset (no `unsafe` block, no package granted `ffi`) cannot read or write
out of bounds, use freed memory, reinterpret a value, read uninitialised memory or have a data race
(`docs/design/memory-safety.md`). A program that breaks this claim is a **soundness bug**, whatever its cause
(checker, backend, C core, standard library). It is handled as `docs/design/soundness-policy.md` says.

## Reporting

- **Preferred: a private report** through GitHub's "Report a vulnerability" on the repository's Security tab
  (https://github.com/klxdev/eider-lang/security/advisories/new). Use it for anything that could be exploited in a
  program that takes input from outside: a crash or corruption reachable from safe code, a flaw in `eider-pkg`,
  `eider toolchain install` or the release signature check.
- **Otherwise** open an issue with the label `soundness` (the reproduction in the open is fine for a soundness bug
  found by a fuzzer or by reading, where no deployed program is at risk).
- Include the smallest program, the output of `eiderc --version`, the platform, and what you saw (a sanitizer
  report is ideal: `EIDER_CFLAGS="-fsanitize=address,undefined" eiderc run prog.ei`).

## What you can expect

A report is acknowledged and given a severity (S0 to S3, in `soundness-policy.md`). An **S0** or **S1** is the
first item of the next release and gets a security advisory on the repository once the fix is out; the advisory and
the `CHANGELOG.md` entry give the first version that had the bug when it is known. A fix is not a
release-note footnote: it has a regression test in `tests/safety/` and is added to the list of past soundness bugs.

## Supported versions

The latest release. A soundness fix is released as a patch of the latest minor series (`0.N.x`).

## Outside this policy

The claim does not cover code in `unsafe` blocks or in packages granted `ffi`, memory leaks, stack and heap
exhaustion, deadlock, side channels, or bugs in clang, lld, libc or the kernel (the list is in `memory-safety.md`).
