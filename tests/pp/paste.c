#include "fixtures/equal.h"

#define RAW(x) #x
#define TEXT(x) RAW(x)
#define JOIN(x,y) x ## y
#define EXPAND_JOIN(x,y) JOIN(x,y)
#define THREE(a,b,c) a ## b ## c
#define VALUE 4
#define item4 83
#define itemVALUE 47
#define SUFFIX _limit
#define size_limit 101
#define COMPARE(x,y) ((x) JOIN(>,=) (y))
#define HEX(n) 0x ## n
#define CHECK(x) (equal(#x, "VALUE") && (x) == 4 && item ## x == 47)

int main(void)
{
    if (JOIN(item, VALUE) != 47) return 1;
    if (EXPAND_JOIN(item, VALUE) != 83) return 2;
    if (EXPAND_JOIN(size, SUFFIX) != 101) return 3;
    if (HEX(1af) != 431) return 4;
    if (!COMPARE(2,2) || COMPARE(3,4)) return 5;
    if (JOIN(,VALUE) + JOIN(VALUE,) != 8) return 6;
    if (1 JOIN(,) + 2 != 3) return 7;
    if (THREE(it,,em4) != 83 || THREE(,,VALUE) != 4) return 8;
    if (!equal(RAW(VALUE), "VALUE") || !equal(TEXT(VALUE), "4")) return 9;
    if (!equal(RAW(   a /**/  b+c   ), "a b+c")) return 10;
    if (!equal(RAW("a\\b\"c" '\n'), "\"a\\\\b\\\"c\" '\\n'")) return 11;
    if (!equal(RAW(), "")) return 12;
    if (!equal(TEXT(JOIN(1e+,3)), "1e+3")) return 13;
    if (!CHECK(VALUE)) return 14;
    /* The wrong argument count would be diagnosed if JOIN were expanded. */
    if (!equal(RAW(JOIN(a)), "JOIN(a)")) return 15;
    return 0;
}
