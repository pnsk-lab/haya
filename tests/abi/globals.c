#include "check.h"

typedef struct {
    long (*fn)(long, long);
    int *cursor;
    int *other;
} Table;
extern int array[4];
extern Table dispatch;
extern int untouched[16];
long difference(long, long);
int *local_address(void);

/* A same-spelling internal symbol exists in each translation unit. */
static int local = 37;

#ifdef ABI_CALLER
long difference(long a, long b) { return a - b; }

int main(void)
{
    CHECK(dispatch.fn == difference);
    CHECK(dispatch.cursor == &array[2]);
    CHECK(dispatch.other == local_address() && dispatch.other != &local);
    CHECK(untouched[9] == 0);
    untouched[9] = 18;
    *dispatch.other = 51;
    CHECK(*local_address() == 51 && local == 37);
    CHECK(array[2] == 31);
    *dispatch.cursor = 92;
    CHECK(dispatch.fn(array[2], untouched[9]) == 74);
    return 0;
}
#else
int array[4] = { 17, 23, 31, 43 };
int untouched[16];
Table dispatch = { difference, array + 2, &local };
int *local_address(void) { return &local; }
#endif
