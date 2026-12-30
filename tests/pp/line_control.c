#include "fixtures/equal.h"

#define LINE __LINE__
#define FILE_NAME __FILE__

int main(void)
{
#line 4\
2 "virtual\x2eunit"
    if (LINE != 42 || !equal(FILE_NAME, "virtual.unit")) return 1;
#line 64 /* The comment belongs to this directive
            even though it spans two physical lines. */
    if (LINE != 64 || !equal(FILE_NAME, "virtual.unit")) return 2;
#line 90 \

    if (LINE != 90) return 3;
#line 100 "a\042b.c"

    if (LINE != 101 || !equal(FILE_NAME, "a\"b.c")) return 4;
    return 0;
}
