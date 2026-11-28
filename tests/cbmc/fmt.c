/* CBMC harness (digit and quote output): ei_str_push_u64, ei_str_push_i64 (MODE 0) and ei_str_push_quoted (MODE 1), run alone (the
   functions are static). MODE 0: for EVERY value below 2^VB (8) and for the extremes UINT64_MAX, 2^63, INT64_MIN and INT64_MAX
   (run concretely: 64-bit division and digit loops exhaust the solver's memory for a symbolic 64-bit value): no access outside
   the 24-byte digit buffer or the String, the String is well formed (len <= cap, NUL after it), its length is the number of digits
   (plus the sign), every digit is decimal, the last is v % 10 and there is no leading zero. The negation 0 - v of an unsigned
   magnitude wraps on purpose (INT64_MIN), so this leg runs without --unsigned-overflow-check. MODE 1: for EVERY string of Q = 2
   non-NUL bytes: the result is a well formed String of exactly the length the escapes need, between two quotes.
   NOT covered (it did not finish in 8 GB at the smallest useful bounds): fmt_int, fmt_pad, ei_str_pad, ei_str_fmt_*. */
#ifndef RT_C /* a mutant check (run.sh) names a broken copy of the file */
#define RT_C "../../core/eider_rt.c"
#endif
#include RT_C
#include <assert.h>
#include <stdint.h>

#ifndef W
#define W 5
#endif
#ifndef Q
#define Q 3
#endif
#ifndef MODE
#define MODE 0
#endif
#ifndef BASE_
#define BASE_ 10
#endif

#ifndef VB
#define VB 8 /* bits of the symbolic values: 64-bit division and digit loops exhaust the solver; the extremes are run concretely */
#endif
uint64_t nondet_u64(void);
int64_t nondet_i64(void);
unsigned char nondet_uchar(void);

/* a value: any below 2^VB, or one of the extremes (the longest digit strings, every buffer at its fullest) */
static uint64_t pick_u(void) {
  unsigned sel = nondet_uchar();
  if (sel & 1) return nondet_u64() & ((1ull << VB) - 1);
  return (sel & 2) ? UINT64_MAX : 0x8000000000000000ull;
}
static int64_t pick_i(void) {
  unsigned sel = nondet_uchar();
  if (sel & 1) return (int64_t)(nondet_u64() & ((1ull << (VB + 1)) - 1)) - (int64_t)(1ull << VB);
  return (sel & 2) ? INT64_MIN : INT64_MAX;
}

static void wf(const ei_String *s) {
  assert(s->len <= s->cap);
  assert(s->p[s->len] == 0);
}

/* digits of v in base b, independent of fmt_int */
static uint64_t ndigits(uint64_t v, unsigned b) {
  uint64_t n = 1;
  while (v >= b) {
    v /= b;
    n++;
  }
  return n;
}

void harness(void) {
#if MODE == 0
  uint64_t v = pick_u();
  ei_String s = ei_str_from("");
  ei_str_push_u64(&s, v);
  wf(&s);
  assert(s.len == ndigits(v, 10));
  /* the digits are decimal, the last one is v % 10, and a first digit of 0 only for v == 0 (the multiplications of a full parse
     back are what a SAT solver cannot do in the memory the legs have) */
  for (uint64_t i = 0; i < s.len; i++) assert(s.p[i] >= '0' && s.p[i] <= '9');
  assert((uint64_t)(s.p[s.len - 1] - '0') == v % 10);
  assert(s.p[0] != '0' || v == 0);
  ei_drop_String(&s);
  int64_t x = pick_i();
  ei_String t = ei_str_from("");
  ei_str_push_i64(&t, x);
  wf(&t);
  uint64_t mag = x < 0 ? (uint64_t)0 - (uint64_t)x : (uint64_t)x;
  assert(t.len == ndigits(mag, 10) + (x < 0));
  assert((x < 0) == (t.p[0] == '-'));
  ei_drop_String(&t);
#elif MODE == 1
  char in[Q + 1];
  uint64_t want = 2;
  for (int i = 0; i < Q; i++) {
    unsigned char ch = nondet_uchar();
    __CPROVER_assume(ch != 0);
    in[i] = (char)ch;
    want += (ch == 34 || ch == 92 || ch == 10 || ch == 9 || ch == 13) ? 2 : 1;
  }
  in[Q] = 0;
  ei_String s = ei_str_from("");
  ei_str_push_quoted(&s, in);
  wf(&s);
  assert(s.len == want);
  assert(s.p[0] == 34 && s.p[s.len - 1] == 34);
  ei_drop_String(&s);
#endif
}
