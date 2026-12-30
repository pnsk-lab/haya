#include "fixtures/equal.h"

#define BLANK
#define RAW(x) #x
#define TEXT(x) RAW(x)
#define WRAP(x) begin x+end
#define LEFT(x) x +end
#define RIGHT(x) begin+ x
#define INSIDE(x) begin+x+end
#define PASTE(a,b) begin+a ## b+end
#define SPACED(a,b) begin+ a ## b+end

int main(void)
{
    /* The whitespace around an empty substitution is observable when
       the result becomes the operand of another macro's # operator. */
    if (!equal(TEXT(WRAP()), "begin +end")) return 1;
    if (!equal(TEXT(WRAP(BLANK)), "begin +end")) return 2;
    if (!equal(TEXT(begin+LEFT()), "begin+ +end")) return 3;
    if (!equal(TEXT(RIGHT()+end), "begin+ +end")) return 4;
    if (!equal(TEXT(INSIDE(BLANK value)), "begin+ value+end")) return 5;
    if (!equal(TEXT(INSIDE(value BLANK)), "begin+value +end")) return 6;
    if (!equal(TEXT(PASTE(,value)), "begin+value+end")) return 7;
    if (!equal(TEXT(SPACED(,value)), "begin+ value+end")) return 8;
    if (!equal(TEXT(PASTE(,)), "begin++end")) return 9;
    if (!equal(TEXT(SPACED(,)), "begin+ +end")) return 10;
    return 0;
}
