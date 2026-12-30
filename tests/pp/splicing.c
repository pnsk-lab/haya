#include "fixtures/equal.h"
#de\
fine ONE 1
#define STEP(x) \
    ((x) + \
     ONE)
#define MINUS -
#define AS_TEXT(x) #x
#define ADJACENT/**/(7)

/* This block physically spans directives.
#error Block comment was interpreted as a directive
*/
int main(void)
{
    int some\
thing = 19;
    if (S\
TEP(something) != 20) return 1;
    if (ADJACENT != 7) return 2;
    if (9 MINUS-1 != 10) return 3;
    if (!equal("ab\
cd", "abcd")) return 4;
    if (!equal(AS_TEXT(before/**/after), "before after")) return 5;
    if (!equal(AS_TEXT(a // comment
                       b), "a b")) return 6;
    if (!equal(AS_TEXT("/*abc*/ //"), "\"/*abc*/ //\"")) return 7;
    return 0;
}
