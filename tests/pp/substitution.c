/* Repeated arguments, reordered ranges and commas at different depths. */
#define COMBINE(a,b,c,d,e,f,g,h) ((h)+(a)*(b)-(c)+(d)*(e)-(f)+(g)+(a))
#define REVERSE(a,b,c,d,e,f,g,h,i) i,h,g,f,e,d,c,b,a
#define PICK(first,unused) first
#define APPLY(fn,x) fn(x)
#define SUM(a,b) ((a)+(b))
#define abcdefghijklmnopqrstuvwxyzABCDE 31
#define abcdefghijklmnopqrstuvwxyzABCDEF 32

static int plus(int a, int b) { return a + b; }
static int square(int x) { return x * x; }

int main(void)
{
    int a[] = { 2, 4, 6 };
    int total = COMBINE(plus(2, 3), a[0], 1 + 2, a[1], 5, a[2], 7, 8);
    if (total != 41) return 1;
    int r[] = { REVERSE(1, a[0], 3, a[1], 5, a[2], 7, 8, 9) };
    for (int i = 0; i < 9; ++i)
        if (r[i] != 9 - i) return 2;
    if (PICK(7, COMBINE(0)) != 7 || PICK(5,) != 5) return 3;
    if (APPLY(square, 3 + 4) != 49) return 4;

    /* Adjacent name lengths straddle a 32-bit boundary. */
    if (SUM(abcdefghijklmnopqrstuvwxyzABCDE, abcdefghijklmnopqrstuvwxyzABCDEF) != 63)
        return 5;
#undef abcdefghijklmnopqrstuvwxyzABCDE
#define abcdefghijklmnopqrstuvwxyzABCDE 99
    if (SUM(abcdefghijklmnopqrstuvwxyzABCDE, 1) != 100) return 6;
    return 0;
}
