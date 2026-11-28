/* CBMC harness (wait queues and the parker state machine): (1) a channel's queue of waiting tasks (wq_push, wq_remove,
   wq_wake) keeps head/tail/wnext/in_wq consistent: MODE 0 for EVERY sequence of M = 2 pushes, removals of any task (queued
   or not) and wakes (one or all) over NT = 2 tasks; MODE 3 for push all, remove any one (twice), wake one or all, over NT = 2 tasks.
   In both: the queue is a list of exactly the tasks with in_wq set, in push order, tail
   is its last element; (2) task_unpark's transitions: from PARKED the task becomes READY and is handed on exactly once, from
   RUNNING it becomes NOTIFIED (a permit, nothing handed on), from NOTIFIED or READY nothing changes (never two hand-ons,
   never a lost wake-up in this order of events). The hand-on is to the batch of the calling thread (batch_set), so no worker is
   needed. Sequential logic only: the interleaving of two threads (the CAS loop against a concurrent park, the poller
   hand-over) and ctx_switch are NOT modelled here (TSan legs; audit F1, F2). Run alone (the functions are static). */
#ifndef RT_C /* a mutant check (run.sh) names a broken copy of the file */
#define RT_C "../../core/eider_rt.c"
#endif
#include RT_C
#include <assert.h>
#include <stdint.h>

#ifndef NT
#define NT 3
#endif
#ifndef M
#define M 6
#endif

unsigned nondet_uint(void);

static ei_task tk[NT];

static void wq_check(ei_chan *c, const _Bool *queued, const unsigned *order, unsigned n) {
  ei_task *x = (ei_task *)c->wq_head, *last = NULL;
  unsigned i = 0;
  while (x) {
    assert(i < n);
    assert(x == &tk[order[i]]);
    assert(x->in_wq);
    last = x;
    x = x->wnext;
    i++;
  }
  assert(i == n);
  assert((ei_task *)c->wq_tail == last);
  for (unsigned k = 0; k < NT; k++) assert(tk[k].in_wq == queued[k]);
}

#if MODE == 0
void harness(void) {
  ei_chan c;
  c.wq_head = c.wq_tail = NULL;
  _Bool queued[NT];
  unsigned order[NT], n = 0;
  ei_batch b;
  b.n = 0;
  batch_set(&b);
  for (int k = 0; k < NT; k++) {
    queued[k] = 0;
    atomic_store(&tk[k].state, T_PARKED);
    tk[k].in_wq = 0;
    tk[k].wnext = NULL;
  }
  for (int step = 0; step < M; step++) {
    unsigned op = nondet_uint() % 3, k = nondet_uint() % NT;
    if (op == 0) {
      if (!queued[k]) { /* a task waits on one channel at a time and is queued once */
        wq_push(&c, &tk[k]);
        queued[k] = 1;
        order[n++] = k;
      }
    } else if (op == 1) {
      wq_remove(&c, &tk[k]);
      if (queued[k]) {
        unsigned j = 0;
        while (order[j] != k) j++;
        for (; j + 1 < n; j++) order[j] = order[j + 1];
        n--;
        queued[k] = 0;
      }
    } else {
      _Bool all = nondet_uint() & 1;
      unsigned woken = 0, before = n;
      unsigned first = n ? order[0] : 0;
      wq_wake(&c, all);
      if (n) {
        woken = all ? n : 1;
        for (unsigned j = 0; j < woken; j++) queued[order[j]] = 0;
        for (unsigned j = woken; j < n; j++) order[j - woken] = order[j];
        n -= woken;
      }
      (void)before;
      (void)first;
    }
    wq_check(&c, queued, order, n);
  }
  batch_set(NULL);
}
#elif MODE == 3
/* the same list, a fixed order: push all NT tasks, remove one nondeterministic task, then wake one or all (smaller than MODE 0,
   so that three tasks fit) */
void harness(void) {
  ei_chan c;
  c.wq_head = c.wq_tail = NULL;
  _Bool queued[NT];
  unsigned order[NT], n = 0;
  ei_batch b;
  b.n = 0;
  batch_set(&b);
  for (int k = 0; k < NT; k++) {
    queued[k] = 0;
    atomic_store(&tk[k].state, T_PARKED);
    tk[k].in_wq = 0;
    tk[k].wnext = NULL;
  }
  for (int k = 0; k < NT; k++) {
    wq_push(&c, &tk[k]);
    queued[k] = 1;
    order[n++] = (unsigned)k;
    wq_check(&c, queued, order, n);
  }
  unsigned k = nondet_uint() % NT;
  wq_remove(&c, &tk[k]);
  unsigned j = 0;
  while (order[j] != k) j++;
  for (; j + 1 < n; j++) order[j] = order[j + 1];
  n--;
  queued[k] = 0;
  wq_check(&c, queued, order, n);
  wq_remove(&c, &tk[k]); /* a second removal changes nothing */
  wq_check(&c, queued, order, n);
  _Bool all = nondet_uint() & 1;
  unsigned woken = all ? n : 1;
  wq_wake(&c, all);
  for (unsigned i = 0; i < woken; i++) queued[order[i]] = 0;
  for (unsigned i = woken; i < n; i++) order[i - woken] = order[i];
  n -= woken;
  wq_check(&c, queued, order, n);
  assert(b.n == (int)woken);
  batch_set(NULL);
}
#elif MODE == 1
void harness(void) {
  ei_task t;
  ei_batch b;
  b.n = 0;
  batch_set(&b);
  int s0 = (int)(nondet_uint() % 4);
  atomic_store(&t.state, s0);
  task_unpark(&t);
  int s1 = atomic_load(&t.state);
  if (s0 == T_PARKED) {
    assert(s1 == T_READY);
    assert(b.n == 1 && b.t[0] == &t);
  } else if (s0 == T_RUNNING) {
    assert(s1 == T_NOTIFIED);
    assert(b.n == 0);
  } else {
    assert(s1 == s0);
    assert(b.n == 0);
  }
  /* a second unpark never hands the task on again */
  unsigned before = (unsigned)b.n;
  task_unpark(&t);
  assert((unsigned)b.n == before + (s0 == T_PARKED ? 0u : 0u));
  batch_set(NULL);
}
#endif
