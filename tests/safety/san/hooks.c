/* Test-only hooks for tests/safety/san: each breaks, from C, an invariant the language keeps, so that code the compiler
   generated then makes a bad access for the sanitizer to report. Bound in Eider as `extern "c" fn name(buf: List[u8])`, so
   C receives (const uint8_t *p, uint64_t len); the count of a shared buffer is the first word of the 16-byte header
   before the data (core/eider_rt.h ei_buf_hdr). Nothing here reads or writes the buffer's bytes. */
#include <stdint.h>

#if defined(__SANITIZE_ADDRESS__)
#define SAN_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define SAN_ASAN 1
#endif
#endif
#ifdef SAN_ASAN
void __asan_poison_memory_region(void const volatile *addr, uintptr_t size);
void __asan_unpoison_memory_region(void const volatile *addr, uintptr_t size);
#endif

/* Sets the count of the buffer: 1 makes each of two values that share it believe it is the only one (no copy before a
   write, a free at the first drop); the true count put back lets the program end cleanly. */
void san_set_count(const uint8_t *p, uint64_t len, uint64_t n) {
  (void)len;
  ((uint64_t *)(uintptr_t)p)[-2] = n;
}

/* Declares the bytes from `from` on out of bounds (AddressSanitizer: poisoned), as if the allocation ended there;
   san_whole takes it back. Without AddressSanitizer they do nothing. */
void san_cut(const uint8_t *p, uint64_t len, uint64_t from) {
#ifdef SAN_ASAN
  if (from < len) __asan_poison_memory_region(p + from, len - from);
#else
  (void)p; (void)len; (void)from;
#endif
}

void san_whole(const uint8_t *p, uint64_t len) {
#ifdef SAN_ASAN
  __asan_unpoison_memory_region(p, len);
#else
  (void)p; (void)len;
#endif
}
