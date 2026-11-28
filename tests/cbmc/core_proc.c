/* CBMC harness (the core's argument and process code): (1) arg(k), the k-th NUL-separated argument of the input buffer,
   for EVERY buffer content of up to L bytes (separators anywhere, none, trailing, empty arguments) and every k: it returns
   NULL past the last argument, else a pointer inside the buffer (or on its terminator) to a NUL-terminated string; (2)
   out_put/out_u32/out_u64 appends keep out_len <= out_cap and the NUL after the data; (3) spawn_env, the child's environment
   builder of ec_spawn_ex, for EVERY set of up to B environment entries and up to N entries to set, with and without
   clear: the result is NULL-terminated, holds exactly the inherited entries whose NAME is not set, then the new ones, in that
   order, and the calloc'd table is never written past (the sizes `base + n + 1`). Not checked: the rest of ec_spawn_ex (fork,
   pipes, dup2, exec are system calls), which only reads the arrays these functions build; its argument validation is exercised by
   tests/core/os_test.c under ASan+UBSan. Run alone (the functions are static). */
#ifndef CORE_C /* a mutant check (run.sh) names a broken copy of the file */
#define CORE_C "../../core/eider_core.c"
#endif
#include CORE_C
#include <assert.h>
#include <stdint.h>

#ifndef L
#define L 4
#endif
#ifndef B
#define B 2
#endif
#ifndef N
#define N 2
#endif
#ifndef MODE
#define MODE 0
#endif

unsigned nondet_uint(void);
/* CBMC has no body for pthread_once, and does not support key destructors: the harness skips the registration of the
   per-thread buffer key (it only frees the buffers at thread exit, which the harness does not model) */
int pthread_once(pthread_once_t *o, void (*f)(void)) {
  (void)o;
  (void)f;
  return 0;
}
int pthread_setspecific(pthread_key_t k, const void *v) {
  (void)k;
  (void)v;
  return 0;
}
unsigned char nondet_uchar(void);

#if MODE == 0
void harness(void) {
  size_t n = nondet_uint() % (L + 1);
  /* the input buffer, as the host fills it (ec_in): in_len bytes in a buffer with room for the terminator */
  reserve(&in_p, &in_cap, n + 1);
  in_len = n;
  for (size_t i = 0; i < n; i++) in_p[i] = nondet_uchar();
  unsigned k = nondet_uint() % (L + 2);
  const char *a = arg((int)k);
  if (a) {
    assert((const unsigned char *)a >= in_p && (const unsigned char *)a <= in_p + in_len);
    /* a NUL-terminated string inside the buffer (in_p[in_len] is the terminator arg() writes) */
    size_t j = 0;
    while ((const unsigned char *)a + j < in_p + in_len && a[j]) j++;
    assert((const unsigned char *)a + j <= in_p + in_len);
    assert(a[j] == 0 || (const unsigned char *)a + j == in_p + in_len);
  }
  /* it is the k-th: count the separators before it */
  if (a) {
    unsigned seps = 0;
    for (const unsigned char *p = in_p; p < (const unsigned char *)a; p++) seps += *p == 0;
    assert(seps == k);
  } else {
    unsigned seps = 0;
    for (size_t i = 0; i < in_len; i++) seps += in_p[i] == 0;
    /* NULL exactly when fewer than k separators lie in the buffer */
    assert(seps < k);
  }
}
#elif MODE == 1
void harness(void) {
  /* a fixed sequence (a symbolic sequence of appends makes the formula too large): out_put of 0..3 bytes, then a u32, then a u64 */
  out_len = 0;
  unsigned char d[3];
  size_t n = nondet_uint() % 4;
  for (int i = 0; i < 3; i++) d[i] = nondet_uchar();
  out_put(d, n);
  assert(out_len == n && out_len + 1 <= out_cap && out_p[out_len] == 0);
  uint32_t v = nondet_uint();
  out_u32(v);
  assert(out_len == n + 4 && out_len + 1 <= out_cap && out_p[out_len] == 0);
  assert(out_p[n] == (unsigned char)v && out_p[n + 3] == (unsigned char)(v >> 24));
  uint64_t w = ((uint64_t)nondet_uint() << 32) | nondet_uint();
  out_u64(w);
  for (int i = 0; i < 8; i++) assert(out_p[n + 4 + i] == (unsigned char)(w >> (8 * i)));
  assert(out_p[n] == (unsigned char)v && out_p[n + 3] == (unsigned char)(v >> 24));
  assert(out_len == n + 12 && out_len + 1 <= out_cap && out_p[out_len] == 0);
}
#else
static char *envv[B + 1];
void harness(void) {
  /* the inherited environment: B entries "<name>=" with names from {a, b, c}; the new ones likewise */
  static char store[B][3], mine[N][3];
  size_t nb = nondet_uint() % (B + 1);
  int n = (int)(nondet_uint() % (N + 1));
  int clear = (int)(nondet_uint() & 1);
  const char *ent[N + 1];
  for (size_t i = 0; i < nb; i++) {
    store[i][0] = (char)('a' + nondet_uint() % 3);
    store[i][1] = '=';
    store[i][2] = 0;
    envv[i] = store[i];
  }
  envv[nb] = NULL;
  environ = envv;
  for (int j = 0; j < n; j++) {
    mine[j][0] = (char)('a' + nondet_uint() % 3);
    mine[j][1] = '=';
    mine[j][2] = 0;
    ent[j] = mine[j];
  }
  char **e = spawn_env(clear, n, ent);
  __CPROVER_assume(e != NULL); /* a failed calloc returns NULL, which the caller (ec_spawn_ex) turns into -ENOMEM */
  size_t m = 0;
  if (!clear)
    for (size_t i = 0; i < nb; i++) {
      int hidden = 0;
      for (int j = 0; j < n; j++) hidden |= store[i][0] == mine[j][0];
      if (!hidden) assert(e[m++] == store[i]);
    }
  for (int j = 0; j < n; j++) assert(e[m++] == mine[j]);
  assert(e[m] == NULL);
  free(e);
}
#endif
