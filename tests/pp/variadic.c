#include "fixtures/equal.h"

#define PASS(...) __VA_ARGS__
#define SPELL(...) #__VA_ARGS__
#define ARGS 5, 6
#define THIRD(a,b,c,...) c
#define SELECT(a,b,c,fn,...) fn
#define ONE(x) (x)
#define TWO(x,y) ((x) + (y))
#define THREE(x,y,z) ((x) + (y) + (z))
#define SUM(...) SELECT(__VA_ARGS__, THREE, TWO, ONE, unused)(__VA_ARGS__)
#define APPEND(first,...) first __VA_ARGS__
#define CALL(fn,...) fn(__VA_ARGS__)

static int subtract(int x, int y) { return x - y; }

int main(void)
{
    int a[] = { PASS(1, 2, ARGS, 7) };
    if (sizeof(a) / sizeof(*a) != 5 || a[3] != 6) return 1;
    if (SUM(3) != 3 || SUM(4, 5) != 9 || SUM(1, 2, 3) != 6) return 2;
    if (SUM(ARGS) != 11) return 3;
    if (SUM(subtract(14,3), 5, SUM(3, 4)) != 23) return 4;
    if (THIRD(9, 8, 7, 6, 5) != 7) return 5;
    if (APPEND(3,) != 3 || APPEND(3, + 4) != 7) return 6;
    if (CALL(subtract, ARGS) != -1) return 7;
    if (!equal(SPELL( a ,b/**/c, ARGS ), "a ,b c, ARGS")) return 8;
    if (!equal(SPELL(), "")) return 9;
    if (1 PASS() + 1 != 2) return 10;
    return 0;
}
