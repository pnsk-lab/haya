/* Compile each side separately to check the SysV AMD64 register boundary. */
#include <stdarg.h>

typedef unsigned __int128 U;
typedef __int128 S;
typedef struct { union { U value; unsigned long words[2]; } data; } Box;
typedef struct { long tag; U value; } Record;

#define PAIR(hi, lo) (((U)(hi) << 64) | (U)(lo))
#define X PAIR(0x81ab23cd45ef6709UL, 0x1837567492b0dfeeUL)
#define Y PAIR(0x3201fe984567adcbUL, 0xcbefa70142890011UL)
#define Z (-(S)PAIR(0x3fedab1298804321UL, 0x4798351897230011UL))

S three(U a, S b, U c);
U spill(long a, long b, long c, long d, long e, U x, long tail, long word, S y);
Box nested(Box x, U y, Box z);
Record hidden(U x, S y, U z, long tail);
U scan(U x, long tag, ...);
S callback(S (*fn)(U, S, U), U x, S y, U z);

#ifdef ABI_CALLER
#define CHECK(expr) do { if (!(expr)) return __LINE__; } while (0)
int main(void) {
    Box a = { .data.value = X }, b = { .data.value = Y };
    S neg = Z;
    CHECK(three(X, neg, Y) == Z);
    CHECK(callback(three, X, Z, Y) == Z);
    CHECK(spill(1, 2, 3, 4, 5, X, 6, 7, (S)-1) == X);
    CHECK(spill(1, 2, 3, 4, 5, a.data.value, 6, 7, neg) == Y);
    Box r = nested(a, X, b);
    CHECK(r.data.words[0] == 0xcbefa70142890011UL);
    CHECK(r.data.words[1] == 0x3201fe984567adcbUL);
    Record out = hidden(X, Z, Y, 73);
    CHECK(out.tag == 73 && out.value == Y);
    CHECK(scan(X, 9L, Z, Y, 10L, 11L, X, b) == Y);
    return 0;
}
#else
S three(U a, S b, U c) {
    if (a != X || c != Y) return 0;
    return b;
}

S callback(S (*fn)(U, S, U), U x, S y, U z) {
    return fn(x, y, z);
}

/* x cannot fit in the one remaining GP register. tail still uses R9,
   word leaves the overflow area eight bytes short of y's alignment. */
U spill(long a, long b, long c, long d, long e, U x, long tail, long word, S y) {
    if (a != 1 || b != 2 || c != 3 || d != 4 || e != 5) return 0;
    if (x != X || tail != 6 || word != 7) return 0;
    if (y == -1) return x;
    if (y == Z) return Y;
    return 0;
}

Box nested(Box x, U y, Box z) {
    if (x.data.value != X || y != X) return x;
    return z;
}

/* The hidden result pointer consumes RDI, forcing z to the stack. */
Record hidden(U x, S y, U z, long tail) {
    Record r = { tail, z };
    if (x != X || y != Z) r.tag = 0;
    return r;
}

U scan(U x, long tag, ...) {
    va_list ap;
    va_start(ap, tag);
    S y = va_arg(ap, S);
    U z = va_arg(ap, U);
    long tail = va_arg(ap, long);
    long word = va_arg(ap, long);
    U aligned = va_arg(ap, U);
    Box b = va_arg(ap, Box);
    va_end(ap);
    if (x != X || tag != 9 || y != Z || z != Y) return 0;
    if (tail != 10 || word != 11 || aligned != X) return 0;
    return b.data.value;
}
#endif
