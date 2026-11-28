/* CBMC harness (channel queue): the ring buffer of ei_chan (ei_chan_init, send, recv, close, len, at, destroy; slot is
   static, so the harness includes the file: run it alone) behaves as a FIFO for EVERY interleaving of up to M sends and
   receives, across the growth from 0 to 4 and from 4 to 8 slots (the wrap of the head included), for elements of
   ES = 0, 1 and 2 bytes (ES, not S: eider_rt.c has a global named S): what recv returns is the oldest element sent, ei_chan_at(i) is the i-th oldest, len is the number
   queued, and no access leaves the buffer. The mutex and the condition variable are CBMC's models; the waits of a
   task (chan_wait, wq_*) are in wait_queue.c, and a blocking recv on an empty open channel is not run (it needs another
   thread). Elements are ES-byte tags: the n-th send carries n. */
#ifndef RT_C /* a mutant check (run.sh) names a broken copy of the file */
#define RT_C "../../core/eider_rt.c"
#endif
#include RT_C
#include <assert.h>
#include <stdint.h>

#ifndef ES
#define ES 1
#endif
#ifndef M
#define M 9
#endif

_Bool nondet_bool(void);
unsigned nondet_uint(void);
/* CBMC has no bodies for these (the mutex and condition variable are not what is checked here) */
int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
int pthread_mutexattr_init(pthread_mutexattr_t *a) { (void)a; return 0; }
int pthread_mutexattr_destroy(pthread_mutexattr_t *a) { (void)a; return 0; }

static void tag(unsigned char *e, unsigned n) {
  for (int k = 0; k < ES; k++) e[k] = (unsigned char)(n >> (4 * k));
}
static int is_tag(const unsigned char *e, unsigned n) {
  for (int k = 0; k < ES; k++)
    if (e[k] != (unsigned char)(n >> (4 * k))) return 0;
  return 1;
}

void harness(void) {
  ei_chan c;
  ei_chan_init(&c, ES);
  unsigned sent = 0, got = 0;
  unsigned char e[ES + 1];
  /* Either a new channel, or one at any state of a full-size ring of 4 (any head, any fill), as a run of sends and receives
     leaves it: the elements are tagged by their position, so the first one queued is tag 0. With this the growth from 4 to 8
     slots, with the head anywhere, is reached in one step. */
  if (nondet_bool()) {
    unsigned h = nondet_uint() % 4, l = nondet_uint() % 5;
    c.buf = ei_alloc_n(4, ES);
    c.cap = 4;
    c.head = h;
    c.len = l;
    for (unsigned i = 0; i < l; i++) tag(slot(&c, i), i);
    sent = l;
  }
  for (int step = 0; step < M; step++) {
    if (nondet_bool()) {
      tag(e, sent);
      ei_chan_send(&c, e);
      sent++;
    } else if (sent > got) { /* a recv on an empty open channel would block */
      unsigned char o[ES + 1];
      assert(ei_chan_recv(&c, o));
      assert(is_tag(o, got));
      got++;
    }
    assert(ei_chan_len(&c) == sent - got);
    assert(c.len <= c.cap);
    assert(c.len == 0 || c.head < c.cap);
    for (unsigned i = 0; i < c.len; i++) assert(is_tag((unsigned char *)ei_chan_at(&c, i), got + i));
  }
  if (nondet_bool()) ei_chan_close(&c);
  /* a closed channel hands out what is queued, then reports the end */
  if (c.closed) {
    unsigned char o[ES + 1];
    while (sent > got) {
      assert(ei_chan_recv(&c, o));
      assert(is_tag(o, got));
      got++;
    }
    assert(!ei_chan_recv(&c, o));
  }
  ei_chan_destroy(&c);
}
