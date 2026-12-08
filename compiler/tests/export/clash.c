/* Two libraries that both export a record `Pt`: with EIDER_<NAME>_PREFIXED defined before the
   include, a header's records are `<name>_R_<Record>` (run.sh). */
#include <stdio.h>
#define EIDER_NESTED_PREFIXED
#define EIDER_POINTS_PREFIXED
#include "nested.h"
#include "points.h"

int main(void) {
    nested_R_Seg g = { { 1, 2 }, { 5, 8 } };
    nested_R_Pt m = eider_mid(g);
    points_R_Pt p = { 40, 2 };
    printf("%d %d %lld\n", m.f_x, m.f_y, (long long)eider_pt_sum(p));
    return 0;
}
