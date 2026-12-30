#include "check.h"

typedef struct { long id; double xy[2]; long stamp; } Block;
typedef struct { unsigned char bytes[17]; } Label;
typedef Block (*Edit)(Block, long);

Block compose(long, long, Block, long, long, long, long, double, long);
Block apply(Edit, Block, long);
Label attach(long, long, long, long, long, Label, long);

#ifdef ABI_CALLER
static Block translate(Block b, long k)
{
    b.id += k;
    b.xy[0] -= k;
    return b;
}

int main(void)
{
    Block base = { 8, { 1.25, -6.5 }, 0x123456789abcL };
    Block b = compose(1, 2, base, 3, 4, 5, 6, 0.5, 7);
    CHECK(b.id == 148 && b.xy[0] == 1.75 && b.xy[1] == -7.0);
    CHECK(b.stamp == 0x123456789abdL);
    CHECK(base.id == 8 && base.xy[0] == 1.25 && base.stamp == 0x123456789abcL);
    b = apply(translate, b, 5);
    CHECK(b.id == 153 && b.xy[0] == -3.25 && b.xy[1] == -7.0);
    Label label = {{ 17, 21 }};
    label.bytes[16] = 150;
    Label next = attach(1, 2, 3, 4, 5, label, 6);
    CHECK(next.bytes[0] == 32 && next.bytes[1] == 21 && next.bytes[16] == 156);
    CHECK(label.bytes[0] == 17 && label.bytes[16] == 150);
    return 0;
}
#else
/* The hidden return-buffer pointer consumes the first INTEGER register.
   b, f and g travel on the stack, while offset still uses xmm0. */
Block compose(long a, long z, Block b, long c, long d, long e, long f,
              double offset, long g)
{
    b.id += a + 2*z + 3*c + 4*d + 5*e + 6*f + 7*g;
    b.xy[0] += offset;
    b.xy[1] -= offset;
    b.stamp++;
    return b;
}

Block apply(Edit fn, Block b, long k) { return fn(b, k); }

/* The stack slot for a 17-byte argument occupies 24 bytes. */
Label attach(long a, long b, long c, long d, long e, Label label, long f)
{
    label.bytes[0] += a + b + c + d + e;
    label.bytes[16] += f;
    return label;
}
#endif
