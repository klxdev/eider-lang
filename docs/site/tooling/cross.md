# Cross-compiling: static Linux executables

```
eider build app.ei --target x86_64-linux-musl      # a static executable
eiderc build app.ei --target aarch64-linux-musl    # for another architecture: see "AArch64" below
eiderc build app.ei                                # with `[build] target` in eider.toml: that target
```

`--target <triple>` builds the program for another Linux target as a **static executable**: no
interpreter and no shared libraries, so it runs on a host without the build machine's libc.
The supported triples are `x86_64-linux-musl` and `aarch64-linux-musl` (`x86_64-unknown-linux-musl`
and `aarch64-unknown-linux-musl` are accepted). It goes with `build` and `emit-llvm`; a program
built for another machine is not run by `run` or `test`, and `--lib`, `--wasm` and `--wasm-core`
have targets of their own.

## A default target in eider.toml

A package that is always deployed as a static executable names its target once:

```toml
[build]
target = "x86_64-linux-musl"
```

`build` and `emit-llvm` then build a program for that target without the option. The manifest is the
`eider.toml` nearest above the source file (the one `[crypto] provider` is read from). `--target
<triple>` on the command line goes before it, and `--target host` builds for this machine whatever
the manifest says. `run`, `test`, `check` and the library builds (`--lib`, `--wasm`, `--wasm-core`)
do not read it: they are for this machine or have a target of their own. A triple that is not
supported is a usage error (exit 2) naming `eider.toml`. The target is part of the build cache key
like one given by `--target`.

## What the build host provides

Eider adds no tool of its own for this. `--target` uses the clang that already builds your
programs, and three things for the target that a distribution packages (the kernel's headers are used
when they are there and not needed):

| What | Files | Fedora | Debian, Ubuntu | Alpine |
|---|---|---|---|---|
| the linker | `ld.lld` | `lld` | `lld` | `lld` |
| musl, headers and static libraries | `stdio.h`, `bits/alltypes.h`; `libc.a`, `crt1.o`, `crti.o`, `crtn.o` | `musl-devel`, `musl-libc-static` | `musl-dev` | `musl-dev` |
| the Linux kernel's headers (optional) | `linux/netlink.h`, `asm/unistd.h` | `kernel-headers` | `linux-libc-dev` | `linux-headers` |
| the compiler runtime | `libclang_rt.builtins*.a`, or `libgcc.a` | `compiler-rt` | `libclang-rt-<n>-dev` | `compiler-rt` |

The C core includes the kernel's headers for netlink, TUN/TAP and the sandbox's filter when the
sysroot has them, and writes the few numbers out itself when it has not, so a musl sysroot without
them builds as it did before 0.10.2. The compiler
runtime holds the helpers the compiler calls instead of emitting code; on AArch64 musl's `printf`
needs them for `long double` (`__multf3`, `__fixtfsi` and the like), so nothing links without it.

For the machine's own architecture the packages installed in the usual way are enough (the
compiler runtime is clang's own, or the machine's libgcc): on an x86-64 Fedora,
`dnf install clang lld musl-devel musl-libc-static`, then
`eiderc build app.ei --target x86_64-linux-musl`.

For another architecture, put the target's packages in a directory and name it with
`EIDER_SYSROOT`. No root is needed, the packages are only unpacked:

```
# Fedora, on x86-64, for AArch64
mkdir sysroot && cd sysroot
dnf download --forcearch=aarch64 musl-devel musl-libc-static kernel-headers compiler-rt
for f in *.rpm; do rpm2archive -n < $f | tar -x; done
cd .. && EIDER_SYSROOT=$PWD/sysroot eiderc build app.ei --target aarch64-linux-musl
```

The same works with Alpine's `musl-dev`, `linux-headers` and `compiler-rt` packages for `aarch64`
(each `.apk` is a tar archive: `tar -xzf <file>.apk -C sysroot`) and with Debian's `musl-dev` and
`libclang-rt-19-dev` for `arm64` and `linux-libc-dev` (`ar x <file>.deb`, then
`tar -xf data.tar.xz -C sysroot`). A musl cross toolchain (musl.cc) or a sysroot made by any other
tool works as well, as long as the files of the table are in it. zig is one way to get a
toolchain (`scripts/release.sh` builds the release binaries with `zig cc`), not a requirement.

### Where the C library is looked for

1. clang as it is: `clang --target=<triple> -static -fuse-ld=lld`, with
   `--sysroot=$EIDER_SYSROOT` when that is set (the C runtime with `$CC`, else `clang`, since `cc` may
   be gcc, which has no `--target`). A clang that finds a C library and a compiler runtime for the
   target by itself, or in the sysroot's `usr/include` and `usr/lib`, is used this way, as before.
   The test program refuses glibc's headers, so a clang that falls back to the machine's own C
   library is not taken for one that found musl.
2. When that does not link a test program, the driver looks for the parts itself, under
   `$EIDER_SYSROOT` when it is set and else on this machine, and names them to clang (`-nostdlibinc
   -isystem <headers>`, and a link with `-nostdlib`, musl's start files, `-lc` and the compiler
   runtime's archive):
   - musl, in the first of these that holds `bits/alltypes.h`, `libc.a`, `crti.o`, `crtn.o` and a
     `crt1.o` for the target's machine: `usr/<triple>/{include,lib64}` or `{include,lib}` (Fedora),
     `<triple>/{include,lib}` (a musl cross toolchain), `usr/include/<triple>` with
     `usr/lib/<triple>` (Debian), `usr/lib/musl/{include,lib}` (Arch), and in a sysroot also
     `usr/{include,lib}` (Alpine) and `{include,lib}` (a musl install prefix). On the machine itself
     only the directories named for the target are looked at, never its own `/usr/include`;
   - the kernel's headers, when musl's directory does not hold them: `usr/include/<arch>-linux-gnu`
     or `usr/<arch>-linux-gnu/include` for `asm/` together with `usr/include` for `linux/` (Debian),
     else a `usr/include` that holds both, in a sysroot or when this machine has the target's
     architecture. They are searched last (`-idirafter`), so another C library's headers in the same
     directory never come before musl's;
   - the compiler runtime: `libclang_rt.builtins` for the architecture (or a `libgcc.a` under a
     directory named for it) below the sysroot's `usr/lib/clang*`, `usr/lib/llvm*` or `usr/lib/gcc*`
     (also under `usr/lib64` and `lib`), else below this clang's resource directory, else the libgcc
     clang names for the target. One anywhere else can be named in `EIDER_CFLAGS` by its path.

`eider build --target` checks this before it compiles anything: it builds a small C program with
the same compiler, flags and parts, and when that fails it stops at once (exit 1), shows the
compiler's error and says which part is missing (the C headers, the kernel's headers, lld, the C
library or the compiler runtime) and, when it found a musl itself, where. A machine without them can
still build [an object to link on the target](#an-object-to-link-on-the-target).

The target, the sysroot and the directories found are in the command line of every unit and of the
link, so they are part of the build cache key; so are the contents of the C library: the sysroot's
`usr/lib/libc.a` when clang links through `--sysroot`, and musl's `libc.a`, its start files and the
compiler runtime when the driver names them. A sysroot updated in place is therefore not a cache hit.

A program that imports `core/crypto` links a crypto backend built for the host, which `--target`
does not rebuild; build it for the target and pass it with `-l` and `EIDER_CFLAGS` (`-L...`) until
the backends are built per target.

In the program, `sys.ARCH` and `sys.OS` (`import core.sys`) name the target, so code can choose by
them at compile time; see [the compiler's page](compiler.md#the-target-sysarch-and-sysos).

## What differs in a static musl binary

- **Names.** `getaddrinfo` reads `/etc/hosts` and `/etc/resolv.conf` and asks the DNS servers
  itself: there is no NSS (no `nsswitch.conf`, so no mDNS, LDAP, `systemd-resolved` or other
  modules). `net.lookup` is affected. Without an `/etc/resolv.conf` (a container built from
  nothing) musl asks a DNS server at 127.0.0.1.
- **Thread stacks.** musl's default for a thread is 128 KiB (glibc: the stack limit, usually
  8 MiB). Eider's own threads, the main thread included, and its tasks get the runtime's stack sizes
  on either C library, so Eider code is not affected (the probe in `tests/cross` runs a task with the
  defaults). A thread that a C library creates itself (`extern "c"` code calling `pthread_create`)
  gets musl's default unless it sets a size.
- **The allocator.** musl's `malloc` takes one lock, so a program that allocates from many threads
  at once is slower than with glibc's per-thread arenas; a single-threaded program is not.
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

For a static executable (`-static` in the last line), add `-DEC_STATIC_LIBM` to `F`: without it
the functions of `std.math` are not linked in, and give NaN.

`<toolchain>` is an installed Eider of the same version (`~/.eider/toolchains/<version>`), or a
checkout of eider-lang. Add the `-l` libraries the program's packages name (`[ffi] libs`), and
for a program that imports `core/crypto` the crypto backend built for the target.

With `--object`, `--target` also takes the glibc triples `x86_64-linux-gnu` and
`aarch64-linux-gnu` (which, without `--object`, are a usage error: Eider does not link against a
foreign glibc). Without `--target` the object is for the build machine. `-g`, `--no-opt` and the
`-O`, `-g` and sanitizer flags of `EIDER_CFLAGS` apply; the object is compiled as one unit and is
not cached.

## AArch64

`eiderc build app.ei --target aarch64-linux-musl` builds a static AArch64 executable on an x86-64
machine with the four parts above for `aarch64`. Earlier releases stopped at the compiler
runtime (`unable to find library -lgcc`): clang ships none for a foreign target and looked for
libgcc. The driver now finds compiler-rt's builtins in the sysroot or beside clang and names them.

Tasks switch with a few instructions of assembly on x86-64 and on AArch64 (#179), so a musl
program has tasks on both; before, AArch64 used `ucontext`, which musl does not have, and a musl
AArch64 program ran its tasks as OS threads. `tests/core/run.sh` runs the task tests as a static
x86-64 musl program, and builds them for AArch64 (glibc and musl), running them only where
`qemu-aarch64` is installed or the machine is AArch64. On other architectures tasks need glibc.

Native aarch64 was exercised for 0.8.1 on AWS Graviton (Ubuntu 24.04, clang 18.1.3): the compiler
built natively there and ran `tests/core` (including its TSan and ASan+UBSan runs), `tests/safety`
and the task tests with no failures. The full compiler suite and `tests/std/run.sh` were not run
on arm64, and macOS is untested. These runs are not part of `scripts/verify.sh`.

## Testing

`sh tests/cross/run.sh target/eiderc` (part of `scripts/verify.sh`) tests, on any machine with
clang: the usage errors, the default target in `eider.toml`, and that the build cache keeps a
target's entries apart from the host's and from another sysroot's (with a stand-in C compiler that
drops the cross flags). With a musl for the target it builds a hello-world through `eider.toml`'s
default target and `tests/cross/probe.ei`, which uses a thread, a TCP connection, a file and a child
process, for `x86_64-linux-musl`, checks that each executable has no interpreter and no dynamic
section, and runs them; and it builds the probe for `aarch64-linux-musl`, checks that it is a static
AArch64 executable, and runs it on an AArch64 machine or under `qemu-aarch64` (elsewhere it says
"built, not run"). The musl is found as above: `$EIDER_SYSROOT`, or the machine's own packages;
`$EIDER_SYSROOT_AARCH64` names a sysroot for the AArch64 leg alone. A leg whose target this machine
cannot build is skipped with the driver's reason; with the variable set, a build that fails is a
failure.
