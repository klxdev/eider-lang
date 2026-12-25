#!/bin/sh
# Bounded model checking of the C core's buffer code with CBMC (docs/design/c-core-audit.md, plan item 2): each harness in
# tests/cbmc/ is checked for every input within its stated bound, with pointer, bounds and overflow checks on. A harness
# with cases (str_cat) runs once per case: every case in one formula exhausts the solver's memory.
# Skips, with the reason, where cbmc is absent (the Fedora 44 release image has it, scripts/release-env/).
cd "$(dirname "$0")/../.." || exit 1
if ! command -v cbmc >/dev/null 2>&1; then echo "skip cbmc: cbmc is not installed (the release image has it, scripts/release-env/)"; exit 0; fi
# the checks run side by side, at most $CBMC_JOBS at once: half the CPUs, and no more than have 6 GB each of the memory
# that is free now (timer_heap takes 5 GB; one that the kernel kills for want of memory is a failure)
self=tests/cbmc/run.sh
if [ -z "$CBMC_JOBS" ]; then
  CBMC_JOBS=$(($(nproc 2>/dev/null || echo 2) / 2))
  m=$(awk '/^MemAvailable/ { print int($2 / 6000000) }' /proc/meminfo 2>/dev/null)
  [ -n "$m" ] && [ "$m" -lt "$CBMC_JOBS" ] && CBMC_JOBS=$m
  [ "$CBMC_JOBS" -lt 1 ] && CBMC_JOBS=1
  export CBMC_JOBS
fi
jobs=$CBMC_JOBS
. scripts/side-by-side.sh
fail=0; mut=
OPTS="-DEI_RT_PORTABLE --object-bits 14 --bounds-check --pointer-check --signed-overflow-check --unsigned-overflow-check --unwind 40 --unwinding-assertions"
check() { # name file [extra flags]
  mine check "$@" || return
  name=$1; f=$2; shift 2
  out=$(cbmc core/eider_rt.c "tests/cbmc/$f.c" --function harness $OPTS "$@" 2>&1)
  if echo "$out" | grep -q "^VERIFICATION SUCCESSFUL"; then
    echo "ok   cbmc $name: $(echo "$out" | grep -o '[0-9]* of [0-9]* failed')"
  else
    echo "FAIL cbmc $name"; echo "$out" | grep -E "FAILURE|failed|ERROR|too many" | head -8; fail=1
  fi
}
# a harness that includes core/eider_rt.c itself (to reach its static functions) is checked alone
check_alone() { # name file [extra flags]
  mine check_alone "$@" || return
  name=$1; f=$2; shift 2
  out=$(cbmc "tests/cbmc/$f.c" --function harness ${OPTS%--unwind 40*}"$@" --unwinding-assertions 2>&1)
  if echo "$out" | grep -q "^VERIFICATION SUCCESSFUL"; then
    echo "ok   cbmc $name: $(echo "$out" | grep -o '[0-9]* of [0-9]* failed')"
  else
    echo "FAIL cbmc $name"; echo "$out" | grep -E "FAILURE|failed|ERROR|too many" | head -8; fail=1
  fi
}
check_alone timer_heap timer_heap -DN=4 --unwind 5
# The harnesses below include the file they check; each has its own bounds (--unwind, --object-bits) and is run alone. Memory is the
# limit (the whole runtime is one formula): the bounds are the largest that finished in 8 GB, see docs/design/c-core-audit.md.
COMMON="-DEI_RT_PORTABLE --bounds-check --pointer-check --signed-overflow-check --unwinding-assertions --slice-formula"
U=--unsigned-overflow-check
chk() { # name expect(ok|fail) harness extra-flags... : expect fail = a mutant, which must be caught (VERIFICATION FAILED)
  [ -n "$mut" ] || mine chk "$@" || return
  name=$1; want=$2; f=$3; shift 3
  out=$(timeout 600 cbmc "tests/cbmc/$f.c" -Icore --function harness $COMMON "$@" 2>&1)
  if echo "$out" | grep -q "^VERIFICATION SUCCESSFUL"; then got=ok; elif echo "$out" | grep -q "^VERIFICATION FAILED"; then got=fail; else got=error; fi
  why=; [ "$want" = fail ] && why=" [$(echo "$out" | grep -m1 'FAILURE' | cut -c1-90)]" # what caught the mutant (an unwinding assertion would not be a catch)
  if [ "$got" = "$want" ]; then echo "ok   cbmc $name: $got ($(echo "$out" | grep -o '[0-9]* of [0-9]* failed'))$why"
  else echo "FAIL cbmc $name: expected $want, got $got"; echo "$out" | grep -E "FAILURE|failed|ERROR|too many|rror" | head -6; fail=1; fi
}
mutant() { # name harness source-file sed-expression extra-flags... : the harness run on a broken copy of the source must fail
  mine mutant "$@" || return
  name=$1; f=$2; src=$3; ex=$4; shift 4
  mut=$(mktemp -d)/mut_tmp.c # (not in the checkout, whose files are the inputs of scripts/green.sh)
  sed "$ex" "$src" > "$mut"
  if cmp -s "$src" "$mut"; then echo "FAIL cbmc mutant $name: the edit did not change $src"; fail=1; rm -rf "${mut%/*}"; mut=; return; fi
  case $src in *core.c) def='-DCORE_C="mut_tmp.c"' ;; *) def='-DRT_C="mut_tmp.c"' ;; esac
  chk "mutant $name" fail "$f" "$def" "-I${mut%/*}" "$@"
  rm -rf "${mut%/*}"; mut=
}
chk core_arg ok core_proc -DMODE=0 -DL=4 --unwind 8 --object-bits 14 $U
chk core_out ok core_proc -DMODE=1 --unwind 9 --object-bits 8 $U
chk core_env ok core_proc -DMODE=2 --unwind 8 --object-bits 14 $U
chk chan_queue ok chan_queue -DES=1 -DM=5 --unwind 10 --object-bits 12 $U
chk push_digits ok fmt -DMODE=0 --unwind 22 --object-bits 9
chk push_quoted ok fmt -DMODE=1 -DQ=2 --unwind 5 --object-bits 9 $U
chk wait_queue ok wait_queue -DMODE=0 -DNT=2 -DM=2 --unwind 5 --object-bits 9 $U
chk wait_queue_fixed ok wait_queue -DMODE=3 -DNT=2 --unwind 5 --object-bits 9 $U
chk task_unpark ok wait_queue -DMODE=1 --unwind 8 --object-bits 14 $U
# mutants: each breaks one line of the code under check, and the harness must catch it
mutant chan_growth_head chan_queue core/eider_rt.c 's/^    c->head = 0;$//' -DES=1 -DM=5 --unwind 10 --object-bits 12 $U
mutant push_u64_buffer fmt core/eider_rt.c 's/char b\[24\];/char b[20];/' -DMODE=0 --unwind 22 --object-bits 9
mutant quoted_escape fmt core/eider_rt.c 's/ch == 9) {/ch == 8) {/' -DMODE=1 -DQ=2 --unwind 5 --object-bits 9 $U
mutant wq_remove_tail wait_queue core/eider_rt.c 's/if ((ei_task \*)c->wq_tail == x) c->wq_tail = (struct ei_task \*)prev;//' -DMODE=0 -DNT=2 -DM=2 --unwind 5 --object-bits 9 $U
mutant unpark_permit wait_queue core/eider_rt.c 's/atomic_compare_exchange_weak(&t->state, &s, T_NOTIFIED)/atomic_compare_exchange_weak(\&t->state, \&s, T_READY)/' -DMODE=1 --unwind 8 --object-bits 14 $U
mutant spawn_env_size core_proc core/eider_core.c 's/calloc(base + (size_t)n + 1, sizeof \*envp)/calloc(base + (size_t)n, sizeof *envp)/' -DMODE=2 --unwind 8 --object-bits 14 $U
mutant out_u64_loop core_proc core/eider_core.c '/static void out_u64/,/^}/s/i < 8/i < 7/' -DMODE=1 --unwind 9 --object-bits 8 $U
for h in grow_cap buf_alloc list_open_close str_slice; do check $h $h; done
for n in 0 1 2; do for k in 0 1 2; do check "str_cat n=$n k=$k" str_cat -DN=$n -DK=$k; done; done
side_by_side
