/* GNU extension. Directives in arguments run while the unexpanded tokens
   are being collected, including those used for # and ##. */
#include "fixtures/equal.h"

#define ENABLED(n) ((n) == 4)
#define ADD(x, y) ((x) + (y))
#define START ADD(
#define TEXT(x) #x
#define JOIN(x, y) x ## y
#define VALUE 14
#define STEP(x) ((x) + 1)

int main(void)
{
    int sum = START 7,
#if ENABLED(4)
        ((2 + 3)
# if ENABLED(3)
        , )
# elif defined(VALUE) && ENABLED(2 + 2)
        * 4)
# endif
#else
        dead, branch)
#endif
    );
    if (sum != 27) return 1;

    const char *text = TEXT(before
#ifdef VALUE
        VALUE
#endif
        after);
    if (!equal(text, "before VALUE after")) return 2;

    int number_VALUE = 6;
    if (JOIN(number_,
#if ENABLED(4)
        VALUE
#endif
    ) != 6) return 3;

    /* The outer invocation retains the original definition. Argument
       prescan sees the replacement that became current in the meantime. */
    int step = STEP(
#undef STEP
#define STEP(x) ((x) + 5)
        STEP(3));
    if (step != 9 || STEP(1) != 6) return 4;

    const char *from_header = TEXT(
#include "fixtures/argument_end.h"
    if (!equal(from_header, "VALUE + 3") || next_value != 17) return 5;

    int line = ADD(1,
#line 300
        __LINE__);
    if (line != 301 || __LINE__ != 301) return 6;
    return 0;
}
