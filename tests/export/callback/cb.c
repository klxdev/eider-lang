/* A C library that calls back into the program that links it (#289): the `export fn`s of host.ei. */
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

typedef struct { int32_t x, y; } R_Vec2;
typedef struct { double a, b, c; } R_Tri;

int32_t eider_host_add(int32_t a, int32_t b);
int64_t eider_host_len(const char *s);
R_Vec2 eider_host_swap(R_Vec2 v);
double eider_host_sum(R_Tri t);
bool eider_host_even(uint32_t n);
void eider_host_note(int32_t n);
int32_t eider_host_guarded(int32_t b);
int32_t eider_host_wait(int32_t n);
int32_t eider_host_nest(int32_t n);
int32_t eider_shapes__area(int32_t w, int32_t h);

int32_t cb_add(int32_t a, int32_t b) { return eider_host_add(a, b); }
int64_t cb_len(void) {
  char buf[32]; /* text of C's own, valid only for the call */
  strcpy(buf, "from C's stack");
  return eider_host_len(buf);
}
int32_t cb_records(void) {
  R_Vec2 v = {3, 40}, r = eider_host_swap(v);
  R_Tri t = {1.5, 2.5, 3.0};
  return r.x == 40 && r.y == 3 && eider_host_sum(t) == 7.0 && eider_host_even(4) && !eider_host_even(5);
}
void cb_each(int32_t n) {
  for (int32_t i = 0; i < n; i++) eider_host_note(i);
}
int32_t cb_area(int32_t w, int32_t h) { return eider_shapes__area(w, h); }
int32_t cb_guarded(int32_t b) { return eider_host_guarded(b); }
int32_t cb_nest(int32_t n) { return n == 0 ? 0 : 1 + eider_host_nest(n - 1); }

/* The callback waits: it must come back on the same thread, or C's thread-locals would change under it. */
static _Thread_local int mark;
int32_t cb_wait(int32_t n) {
  pthread_t me = pthread_self();
  mark = n;
  int32_t r = eider_host_wait(n);
  return pthread_equal(me, pthread_self()) && mark == n ? r : -1;
}

/* A thread the program did not start. */
static void *other(void *p) {
  int32_t *r = p;
  *r = eider_host_add(*r, 1) + eider_host_guarded(0) + eider_host_wait(5);
  return NULL;
}
int32_t cb_thread(int32_t n) {
  pthread_t t;
  int32_t r = n;
  if (pthread_create(&t, NULL, other, &r) != 0) return -1;
  pthread_join(t, NULL);
  return r;
}

/* Bytes the program lends C for the call, with a callback while C has them. */
void cb_fill(uint8_t *p, uint64_t n) {
  for (uint64_t i = 0; i < n; i++) p[i] = (uint8_t)eider_host_add((int32_t)i, 1);
}
