/* Repeated statement expressions and inlined header macros have disjoint
   locals. Their parents, staged arguments, and addressable objects do not. */
#define INLINE static inline __attribute__((always_inline))
#define NOINLINE static __attribute__((noinline))
#define TWICE(x) x x
#define EIGHT(x) TWICE(TWICE(TWICE(x)))
#define MANY(x) EIGHT(EIGHT(x))
#define BARRIER(x) __asm__ volatile ("" : : "r"(x))

#if defined(__HAYA__) && defined(__OPTIMIZE__)
register unsigned long sp __asm__("rsp");
#define CHECK_FRAME() do { \
    if ((unsigned long)__builtin_frame_address(0) - sp > 384) return -1; \
} while (0)
#else
#define CHECK_FRAME() ((void)0)
#endif

INLINE long mix(long a, long b)
{
    long p = a + 1;
    long q = b + 2;
    BARRIER(p);
    return p * 13 + q;
}

NOINLINE long lexical(long x)
{
    long sum = 0;
    /* Neither the unreferenced declaration nor a dead branch needs a home. */
    char unused[8192];
    if (0) {
        char buf[8192];
        buf[x & 7] = (char)x;
        return buf[x & 7];
    }
    MANY({ long y = x; long z = y + 1; BARRIER(z); sum += z; ++x; })
    CHECK_FRAME();
    return sum + (sizeof unused != 8192);
}

NOINLINE long siblings(long n)
{
    long total = 0;
    MANY(total += mix(n, n + 1);)
    CHECK_FRAME();
    return total;
}

NOINLINE long nested(long n)
{
    long parent = n + 3;
    long value = mix(mix(n, n + 1), mix(n + 2, n + 3));
    return value + parent + mix(n, mix(n + 4, n));
}

NOINLINE long backward(long n)
{
    goto init;
again:
    {
        long other = n + 5;
        BARRIER(other);
        n = other;
    }
    goto finish;
init:;
    /* This object belongs to the entire function block. Earlier nested
       declarations cannot borrow its storage on the back edge. */
    long later = n * 2;
    __asm__ volatile ("" : "+r"(later));
    goto again;
finish:
    return n + later;
}

static long dropped;
NOINLINE void drop(long *p) { dropped += *p; }

NOINLINE long lifetime(int n)
{
    long a = n, *alias = &a;
    for (int i = 0; i < n; ++i) {
        long guard __attribute__((cleanup(drop))) = i + 1;
        long buf[i + 2];
        buf[i] = *alias + guard;
        *alias = buf[i];
        if (i == 7) goto out;
        if (i & 1) continue;
        *alias += ({ long t = i; BARRIER(t); t; });
    }
out:
    return a;
}

int main(void)
{
    if (lexical(3) != 64 * 4 + 63 * 32) return 1;
    if (siblings(3) != 64 * 58) return 2;
    for (long n = 1; n < 32; ++n) {
        long a = 14 * n + 16, b = 14 * n + 44, c = 14 * n + 67;
        if (nested(n) != (a + 1) * 13 + b + 2 + n + 3 + (n + 1) * 13 + c + 2)
            return 3;
        if (backward(n) != n * 3 + 5) return 4;
    }
    if (lifetime(11) != 11 + 36 + 12 || dropped != 36) return 5;
    return 0;
}
