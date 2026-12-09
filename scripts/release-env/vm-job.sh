#!/bin/sh
# The part of vm-run.sh that runs INSIDE the hatchd VM, as root: the settings a verify or test run needs that a bare VM lacks,
# then the command as an unprivileged user in a copy of the workspace on the VM's own disk. Not meant to be run by hand.
#   vm-job.sh <command...>     (the command runs in /work/eider-lang)
sysctl -w vm.max_map_count=1048576 >/dev/null   # the default 65530 makes the core `task (tsan)` tests fail with ENOMEM
sysctl -w kernel.pid_max=4194304 kernel.threads-max=1000000 >/dev/null  # the default pid_max of 32768 runs out under the parallel legs: thread creation fails with EAGAIN ("cannot resolve localhost: Resource temporarily unavailable")
ip link set lo up                               # a bare VM has no loopback: the server tests cannot connect to themselves
ulimit -u 1000000 2>/dev/null                    # threads per user: the parallel legs start thousands (pthread_create fails with EAGAIN at the limit)
sysctl -w vm.overcommit_memory=1 >/dev/null     # thousands of 8 MiB thread stacks: do not let the heuristic refuse their mmap
ulimit -n 1048576                               # the default 1024 is too few descriptors for the server tests
id tester >/dev/null 2>&1 || useradd -m tester
# the host's workspace is a read-only 9P mount, root-owned: an unprivileged user (some tests need one) works on a copy
mkdir -p /work && cp -a /w/. /work/ && chown -R tester:tester /work
extra=
if [ -n "$EIDER_PG_FORWARD" ]; then # PostgreSQL servers started on the host by pg-hatchd.sh: a `podman` that forwards to them
  mkdir -p /usr/local/libexec/podman-shim
  cp "$(dirname "$0")/podman-forward" /usr/local/libexec/podman-shim/podman
  cp "$(dirname "$0")/tcp-forward.py" /usr/local/libexec/podman-shim/
  extra="PATH=/usr/local/libexec/podman-shim:$PATH"
fi
if [ -n "$VM_RELEASE" ]; then # the release key goes to RAM, owned by the job's user, and is removed at the end; zig is mounted at /zig
  mkdir -p /dev/shm/rk && cp /k/release.key /dev/shm/rk/release.key && chown -R tester:tester /dev/shm/rk && chmod 700 /dev/shm/rk && chmod 600 /dev/shm/rk/release.key
  trap 'rm -rf /dev/shm/rk' EXIT
  extra="$extra EIDER_RELEASE_KEY=/dev/shm/rk/release.key ZIG=/zig/zig"
fi
cd /work/eider-lang || exit 1
# build the crypto backend once, before any leg: the first use prints a "compiled in N s" line that fails tests comparing output
if [ -d target/crypto/awslc-src ]; then
  setpriv --reuid=tester --regid=tester --init-groups env HOME=/home/tester sh scripts/crypto-build.sh awslc >/dev/null 2>&1 || true
fi
# setpriv, not runuser: runuser's PAM resets the descriptor limit raised above
# EIDER_SYSROOT, EIDER_SYSROOT_AARCH64: the image's musl sysroots (the cross leg); EIDER_CLANG_FETCH: download the other clang versions of the llvms leg
# (17, 20, 23), which a release needs (a skipped leg stops release.sh)
setpriv --reuid=tester --regid=tester --init-groups env HOME=/home/tester EIDER_SYSROOT=/opt/musl-sysroot EIDER_SYSROOT_AARCH64=/opt/musl-sysroot-aarch64 EIDER_CLANG_FETCH=1 $extra "$@"
rc=$?
# files the caller asked for go back to the host through the writable bind (root writes it)
for f in $VM_COLLECT; do mkdir -p "/out/$(dirname "$f")" && cp -a "/work/eider-lang/$f" "/out/$f" || echo "vm-job: cannot collect $f"; done
echo "vm-job: exit $rc"
exit $rc
