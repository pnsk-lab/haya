enum { north = 13, south = 5, original = 19 };

static int bump(int n) { return n + 1; }

/* During a rescan the currently expanding macro is unavailable. */
#define north south
#define south north
#define original (2 * original)
#define bump(n) (3 * bump(n))
#define ID(x) x
#define NEXT(n) ((n) + 1)
#define CHOOSE NEXT
#define SELECT() CHOOSE
#define TWICE(f, x) f(f(x))
#define TWO_ARGS 10, 3
#define DIFF(a,b) ((a) - (b))
#define UNPACK(args) DIFF(args)
#define FIRST(a,b) a

int main(void)
{
    if (north != 13 || south != 5) return 1;
    if (original != 38 || ID(original) != 38) return 2;
    if (bump(4) != 15 || (bump)(4) != 5) return 3;
    if (ID(bump(1)) != 6) return 4;
    if (NEXT(NEXT(NEXT(2))) != 5) return 5;
    if (SELECT()(6) != 7 || ID(CHOOSE)(7) != 8) return 6;
    if (TWICE(CHOOSE, 6) != 8) return 7;
    if (UNPACK(TWO_ARGS) != 7) return 8;
    if (CHOOSE
        /* newline before the opening parenthesis */
        (8) != 9) return 9;
    if (FIRST(7, DIFF(1)) != 7) return 10;
    return 0;
}
