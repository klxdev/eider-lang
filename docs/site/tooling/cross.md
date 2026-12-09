# Cross-compiling: static Linux executables

```
eider build app.ei --target x86_64-linux-musl      # a static executable
eiderc build app.ei --target aarch64-linux-musl    # see "AArch64" below
```

`--target <triple>` builds the program for another Linux target as a **static executable**: no
interpreter and no shared libraries, so it runs on a host without the build machine's libc.
The supported triples are `x86_64-linux-musl` and `aarch64-linux-musl` (`x86_64-unknown-linux-musl`
and `aarch64-unknown-linux-musl` are accepted). It goes with `build` and `emit-llvm`; a program
built for another machine is not run by `run` or `test`, and `--lib`, `--wasm` and `--wasm-core`
have targets of their own.

## What the build host provides

Eider adds no tool of its own for this. `--target` is a pass-through to the clang that already
builds your programs:

- the IR is built with `clang --target=<triple>`, the C runtime with `$CC` (else `clang`, since
  `cc` may be gcc, which has no `--target`) and the same flags, and everything is linked with
  `-static -fuse-ld=lld`;
- `--sysroot=$EIDER_SYSROOT` is added when `$EIDER_SYSROOT` is set;
- the target is part of the build cache key (the flags are in the command line of each unit).

So the build host needs **clang 17 or newer, lld, and the musl libc for the target**: its headers
(`<sysroot>/usr/include`) and static libraries and start files (`<sysroot>/usr/lib`: `libc.a`,
`crt1.o`, `crti.o`, `crtn.o`). Any source works: a distribution's musl packages (`musl-devel`
and `musl-libc-static` on Fedora, `musl-dev` on Alpine, `musl-tools` on Debian), a musl.cc or
Zig sysroot, or a clang whose musl is installed where it looks. zig is one way to get a toolchain
(`CC="zig cc -target x86_64-linux-musl" EIDER_LLVM_CC=...`, as `scripts/release.sh` does), not a
requirement.

A program that imports `core/crypto` links a crypto backend built for the host, which `--target`
does not rebuild; build it for the target and pass it with `-l` and `EIDER_CFLAGS` (`-L...`) until
the backends are built per target.

In the program, `sys.ARCH` and `sys.OS` (`import core.sys`) name the target, so code can choose by
them at compile time; see [the compiler's page](compiler.md#the-target-sysarch-and-sysos).

`eider build --target` checks this before it compiles anything: it builds a small C program with
the same compiler, flags and sysroot, and when that fails it stops at once, shows the compiler's
error and says which of the parts is missing (the headers, lld, the C library or the compiler
runtime). A machine without them can still build [an object to link on the
target](#an-object-to-link-on-the-target).

## What differs in a static musl binary

- `getaddrinfo` reads `/etc/hosts` and `/etc/resolv.conf` and asks DNS: there is no NSS (no
  `nsswitch.conf`, no mDNS, LDAP or other modules). `net.lookup` is affected.
- A thread's default stack is small (128 KiB in musl), and `malloc` is slower under several threads.
  Raise a thread's stack where a program needs it (the probe in `tests/cross` runs a task with the
  defaults).
- `dlopen` does not work in a static executable.

## An object to link on the target

`--object` stops a build at the program's object file. Nothing is linked, so the build machine
needs only clang, and no C library for the target:

```
eiderc build app.ei --object --target aarch64-linux-gnu -o app.o
```

The object holds the whole Eider program (your code, std and the packages it uses). It becomes
an executable on the target machine, or anywhere with a C compiler and C library for it, by
compiling the C core from the same toolchain version and linking the three:

```
F="-std=c11 -O2 -pthread -I <toolchain>/core"
cc $F -c -o rt.o   <toolchain>/core/eider_rt.c
cc $F -c -o core.o <toolchain>/core/eider_core.c
cc $F -o app app.o rt.o core.o -lm
```

`<toolchain>` is an installed Eider of the same version (`~/.eider/toolchains/<version>`), or a
checkout of eider-lang. Add the `-l` libraries the program's packages name (`[ffi] libs`), and
for a program that imports `core/crypto` the crypto backend built for the target.

With `--object`, `--target` also takes the glibc triples `x86_64-linux-gnu` and
`aarch64-linux-gnu` (which, without `--object`, are a usage error: Eider does not link against a
foreign glibc). Without `--target` the object is for the build machine. `-g`, `--no-opt` and the
`-O`, `-g` and sanitizer flags of `EIDER_CFLAGS` apply; the object is compiled as one unit and is
not cached.

## AArch64

The compiler and the C runtime build and link for `aarch64-linux-musl` against musl's aarch64
headers and libraries. The link then needs the target's compiler runtime (the `__fixtfsi`-style
long-double helpers that musl's `printf` calls): LLVM's `compiler-rt` builtins for aarch64
(`--rtlib=compiler-rt`) or libgcc for the target, which clang does not ship for foreign targets,
so a plain clang on an x86-64 host fails with `unable to find library -lgcc` until you provide it
(through `EIDER_CFLAGS`, or a cross toolchain that includes it). A cross-built aarch64 binary
(the musl release artifact) has not been run.

Native aarch64 was exercised for 0.8.1 on AWS Graviton (Ubuntu 24.04, clang 18.1.3): the compiler
built natively there and ran `tests/core` (including its TSan and ASan+UBSan runs), `tests/safety`
and the task tests with no failures. The full compiler suite and `tests/std/run.sh` were not run
on arm64, and macOS is untested. These runs are not part of `scripts/verify.sh`.

Tasks switch with a few instructions of assembly on x86-64 and on AArch64 (#179), so a musl
program has tasks on both; before, AArch64 used `ucontext`, which musl does not have, and a musl
AArch64 program ran its tasks as OS threads. `tests/core/run.sh` runs the task tests as a static
x86-64 musl program, and builds them for AArch64 (glibc and musl), running them only where
`qemu-aarch64` is installed or the machine is AArch64. On other architectures tasks need glibc.

## Testing

`sh tests/cross/run.sh target/eiderc` (part of `scripts/verify.sh`) builds
`tests/cross/probe.ei`, which uses a thread, a TCP connection, a file and a child process, for
`x86_64-linux-musl`, checks that the executable has no interpreter and no `NEEDED` entries, and
runs it. It needs a musl sysroot in `$EIDER_SYSROOT` and is skipped, with that reason, without one.
