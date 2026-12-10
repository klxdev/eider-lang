#!/bin/sh
# Completeness of the thread crossing points (#189, rule S11): proofs/Eider/Stage5.lean proves that no buffer is
# reachable from two threads *if every point where a value goes to another thread makes it deeply unique first*
# (the generated `own_` glue). This checks the list of points mechanically, so a new one cannot be added without
# this file (and so memory-safety.md) being looked at:
#   1. every IR builtin (compiler/ir.ei, B_*) is classified below as crossing or not; one that is in neither list fails;
#   2. every crossing builtin's generator in compiler/llvm.ei (g_thread) applies own_at to the values it moves;
#   3. a thread is started from exactly the sites known: the generated spawn glue (ei_h_start), the runtime's
#      task/thread start, the DNS thread and the profiler's collector (the last two never see an Eider value).
# Usage: sh tests/safety/crossing.sh
cd "$(dirname "$0")/../.." || exit 1
fail=0

CROSSING="B_SPAWN B_TASK_JOIN B_MUTEX_NEW B_MUTEX_GET B_MUTEX_SET B_MUTEX_UPDATE B_MUTEX_MODIFY B_CHAN_NEW B_CHAN_SEND"
# not crossing: operate on the calling thread's own values. B_CHAN_RECV moves a value that send already made
# unique; B_RANGE_TRY (#260) compares integers; B_CHAN_CLOSE carries no value; B_TASK_CATCH runs its closure on the calling thread. B_TRACE_ADD and
# B_TRACE_RESET write a line number to the calling task's own error trace (#108) and take no value.
# B_LIST_STATIC (#272) makes a List that points at a table in the program's read-only data: nothing moves, and the
# table's header is never written, so a thread that later receives the List (or a copy) shares only constant bytes.
NONCROSSING="B_STR_FROM B_STR_FROM_INT B_LEN B_IS_EMPTY B_STR_PUSH B_STR_APPEND B_LIST_NEW B_MAP_NEW B_LIST_PUSH B_LIST_POP B_LIST_CLEAR B_LIST_CONTAINS B_LIST_SUM B_MAP_INSERT B_MAP_CONTAINS B_MAP_REMOVE B_MAP_GET B_BOX_NEW B_CHAN_RECV B_CHAN_CLOSE B_STR_BYTE B_STR_SLICE B_STR_BYTES B_STR_FROM_BYTES B_STR_PUSH_BYTE B_COPY B_COMPARE B_HASH B_SHOW B_TO_STRING B_MAP_KEYS B_MAP_VALUES B_MAP_ENTRIES B_REF_NEW B_REF_GET B_REF_SET B_REF_READ B_REF_UPDATE B_DEFAULT B_STR_PAD B_FMT_INT B_STR_IS B_FMT_FLOAT B_LIST_INSERT B_LIST_REMOVE B_LIST_TRUNCATE B_LIST_EXTEND B_LIST_SWAP B_LIST_REMOVE_RANGE B_LIST_SLICE B_LIST_FILLED B_MAP_DETERMINISTIC B_TASK_CATCH B_BYTES_LIT B_TEST_FAIL B_TEST_SKIP B_TEST_SKIP_NOW B_TRACE_ADD B_TRACE_RESET B_RANGE_TRY B_LIST_STATIC"

all=$(grep -o 'pub const B_[A-Z0-9_]*' compiler/ir.ei | awk '{print $3}')
for b in $all; do
  case " $CROSSING $NONCROSSING " in *" $b "*) ;; *) echo "FAIL crossing: $b (compiler/ir.ei) is not classified in tests/safety/crossing.sh: does it move a value to another thread?"; fail=1 ;; esac
done
for b in $CROSSING $NONCROSSING; do
  echo "$all" | grep -qx "$b" || { echo "FAIL crossing: $b is classified but no longer in compiler/ir.ei"; fail=1; }
done
[ $fail = 0 ] && echo "ok   crossing: all $(echo "$all" | wc -w) IR builtins are classified ($(echo $CROSSING | wc -w) cross threads)"

# 2. the generator of each crossing builtin owns what it moves
g=$(awk '/^fn g_thread/{f=1} f&&/^}/{exit} f' compiler/llvm.ei)
for k in GK_SPAWN GK_JOIN GK_MXNEW GK_MXGET GK_MXSET GK_CHSEND; do
  body=$(printf '%s\n' "$g" | awk -v k="lower.$k" 'index($0, "if kd == " k) {f=1; print; next} f&&/^    if kd ==/{exit} f')
  if [ -z "$body" ]; then echo "FAIL crossing: g_thread has no branch for $k"; fail=1
  elif printf '%s' "$body" | grep -q 'own_at('; then :
  else echo "FAIL crossing: the $k branch of g_thread does not call own_at"; fail=1; fi
done
# Mutex.modify (#52) runs its closure on the value in place; its generator (not in g_thread) owns the value and the result
# before it unlocks
body=$(awk '/if b == ir.B_MUTEX_MODIFY \{/{f=1} f{print} f&&/ei_h_unlock/{exit}' compiler/llvm.ei)
n=$(printf '%s' "$body" | grep -c 'own_at(')
[ "$n" = 2 ] || { echo "FAIL crossing: the B_MUTEX_MODIFY generator calls own_at $n times before ei_h_unlock (expected 2: the value and the result)"; fail=1; }
[ $fail = 0 ] && echo "ok   crossing: spawn, join, Mutex new/get/set/update/modify and send each own their values (own_at)"

# 3. the places a thread starts
n=$(grep -c 'ei_h_start' compiler/llvm.ei)
[ "$n" = 1 ] || { echo "FAIL crossing: ei_h_start appears $n times in compiler/llvm.ei (expected the one in spawn_)"; fail=1; }
# core/eider_core.c: the resolver's thread, the io_uring reaper (takes no argument: it completes the ring's own
# records, #41) and the namespace job (a C record of numbers and names, joined before the call returns, #245).
# None is handed an Eider value.
for spec in core/eider_rt.c:2 core/eider_core.c:3 core/eider_prof.c:1; do
  f=${spec%:*}; want=${spec#*:}; got=$(grep -c 'pthread_create(' "$f")
  [ "$got" = "$want" ] || { echo "FAIL crossing: $f has $got pthread_create calls (expected $want): a new thread start must be reviewed against S11"; fail=1; }
done
[ $fail = 0 ] && echo "ok   crossing: threads start only from the known sites"
exit $fail
