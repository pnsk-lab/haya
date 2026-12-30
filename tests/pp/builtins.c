#include "fixtures/equal.h"

#if !defined(__STDC__) || __STDC__ != 1
#error Standard conformance flag missing
#endif
#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 201112L
#error These tests target C11 or later
#endif
#if !defined(__STDC_HOSTED__) || (__STDC_HOSTED__ != 0 && __STDC_HOSTED__ != 1)
#error Invalid hosted implementation flag
#endif

#define STR(x) #x
#define EXPAND(x) STR(x)
#define AT __LINE__
#define WHERE __FILE__
#define POSITION 200 "source file.c"

int main(void)
{
    if (sizeof __DATE__ != 12 || sizeof __TIME__ != 9) return 1;
    if (__TIME__[2] != ':' || __TIME__[5] != ':') return 2;
    if (__DATE__[3] != ' ' || __DATE__[6] != ' ') return 3;
#line POSITION
    if (__LINE__ != 200 || AT != 200) return 4;
    if (!equal(WHERE, "source file.c")) return 5;
    if (!equal(EXPAND(AT), "202")) return 6;
#line 39
    if (AT != 39 || !equal(__FILE__, "source file.c")) return 7;
#if __LINE__ != 40
#error The preprocessor and ordinary code disagree about line numbers
#endif
    return 0;
}
