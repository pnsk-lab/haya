/* The -mcmodel=kernel test enables the unresolved reference. A successful
   link then requires a proof that the private callee never enters that arm. */
#ifdef SPECIALIZE_LINK
extern int unavailable(int);
#else
static int unavailable(int x) { return -x; }
#endif

static int select_mode(int x, _Bool enabled)
{
    if (!enabled)
        return x + 1;
    return unavailable(x);
}

static unsigned effects;

int entry(int n, unsigned mode)
{
    _Bool enabled = 0;
    mode &= (0 || 0);
    if (mode && ++effects)
        enabled = 1;
    return select_mode((++effects, n), enabled);
}

static int conflicting(int n)
{
    if (n) return 7;
    return 9;
}

static int escaped(int n)
{
    if (n) return 11;
    return 13;
}

static int (*volatile indirect)(int) = escaped;

static int modified(int n)
{
    int *p = &n;
    *p += 2;
    if (n == 4) return 15;
    return 17;
}

static int recursive(int n)
{
    if (n == 0) return 0;
    return 1 + recursive(n - 1);
}

static int skipped(int n)
{
    if (n == 3) goto exit;
    n &= 0;
exit:
    return n;
}

int delayed(unsigned mode, int jump)
{
    int n = 4;
    mode &= 0;
    if (jump) goto inside;
    if (mode) {
inside:
        n = 8;
    }
    return n;
}

static int late_write(unsigned mode)
{
    mode &= 0;
    mode += 5;
    return mode;
}

/* The bitwise OR of these argument values exceeds the bound. The check
   becomes constant only after each call is considered separately. */
static inline void check_width(unsigned long size)
{
    do {
        if (size > 64)
            unavailable((int)size);
    } while (0);
}

static inline int check_callback(int (*fn)(int))
{
    do {
        if (fn != conflicting)
            unavailable(1);
    } while (0);
    return 3;
}

static inline int classify(int (*fn)(int), int arg)
{
    if (fn == &conflicting) return 5;
    return fn(arg);
}

static inline int advance(int value)
{
    do {
        if (++value == 4)
            effects++;
    } while (0);
    return value;
}

int main(void)
{
    if (entry(5, 99) != 6 || entry(8, 2) != 9 || effects != 2) return 1;
    if (select_mode(11, 0) != 12) return 2;
    if (conflicting(0) != 9 || conflicting(1) != 7) return 3;
    if (escaped(0) != 13 || indirect(1) != 11) return 4;
    if (modified(2) != 15 || recursive(5) != 5) return 5;
    if (skipped(3) != 3 || skipped(1) != 0) return 6;
    if (delayed(1, 0) != 4 || delayed(2, 1) != 8) return 7;
    if (late_write(6) != 5) return 8;
    check_width(sizeof(char[16]));
    check_width(sizeof(char[40]));
    check_width(sizeof(char[64]));
    if (check_callback(conflicting) != 3 || check_callback(&conflicting) != 3) return 9;
    if (classify(conflicting, 0) != 5 || classify(escaped, 0) != 13) return 10;
    if (classify(indirect, 1) != 11 || classify((effects++, conflicting), 0) != 5)
        return 11;
    if (advance(3) != 4 || advance(5) != 6 || effects != 4) return 12;
    if (advance(++effects) != 6 || effects != 5) return 13;
#ifdef BAD_WIDTH
    check_width(65);
#endif
#ifdef BAD_CALLBACK
    check_callback(escaped);
#endif
    return 0;
}
