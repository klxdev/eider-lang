/* The C side of trap.ei and lib.ei: a call back into `export fn host_div`. */
#include <stdint.h>

#ifdef OWN
/* a C library that has an eider_host_div of its own keeps it */
int32_t eider_host_div(int32_t a, int32_t b) { return a - b; }
#else
int32_t eider_host_div(int32_t a, int32_t b);
#endif
int32_t cb_div(int32_t a, int32_t b) { return eider_host_div(a, b); }
