#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
#define DROP(f) __attribute__((__cleanup__(f)))
#define INLINE static inline __attribute__((always_inline))

typedef struct { int held, locks, unlocks; } Lock;
typedef Lock *Guard;
static Lock mutex;
static int errors;
static unsigned events;

INLINE Guard acquire(Lock *lock)
{
    if (lock->held++) ++errors;
    ++lock->locks;
    return lock;
}

INLINE void release(Guard *owner)
{
    if (!*owner || --(*owner)->held) ++errors;
    else ++(*owner)->unlocks;
    *owner = 0;
}

/* 'continue' reaches the increment with the lock still held.  The
   guard's lifetime ends when the loop itself exits. */
#define SCOPED(lock) \
    for (Guard g DROP(release) = acquire(lock), *done = 0; \
         g && !done; done = &g)

INLINE int visit(int mode)
{
    SCOPED(&mutex) {
        if (mutex.held != 1) ++errors;
        if (mode == 1) break;
        if (mode == 2) continue;
        if (mode == 3) goto out;
        if (mode == 4) return mutex.held;
    }
out:
    return mutex.held;
}

static void note(int *n)
{
    events = 10 * events + *n;
    *n = -1;
}

static void last(int **p) { note(*p); }
static void first(int (*a)[]) { note(*a); }

INLINE int nested(int n, int early)
{
    int a DROP(note) = 1, b __attribute__((cleanup(note))) = 2;
    {
        int buf[n] DROP(first);
        buf[0] = 4;
        buf[n - 1] = 3;
        int *tail DROP(last) = &buf[n - 1];
        if (early) return a + b + *tail;
        goto done;
    }
done:
    return b++;
}

typedef struct { long a, b, c; } Triple;
static void erase(Triple *p)
{
    p->a = p->b = p->c = -1;
    ++events;
}

static __attribute__((noinline)) Triple snapshot(long n)
{
    Triple value DROP(erase) = {n, n + 1, n + 2};
    return value;
}

static void finish(int early)
{
    int outer DROP(note) = 1;
    if (early) {
        int inner DROP(note) = 2;
        return;
    }
    ++outer;
}

int main(void)
{
    for (int i = 0; i < 5; ++i) {
        CHECK(visit(i) == (i == 4));
        CHECK(!mutex.held && mutex.locks == i + 1 && mutex.unlocks == i + 1);
    }
    int i = 0;
    for (Guard g DROP(release) = acquire(&mutex); i < 3; ++i) {
        CHECK(g->held == 1);
        if (i == 1) continue;
    }
    for (Guard g DROP(release) = acquire(&mutex); i < 3; ++i)
        ++errors;
    CHECK(!errors && !mutex.held && mutex.locks == 7 && mutex.unlocks == 7);

    CHECK(nested(35, 1) == 6 && events == 3421);
    events = 0;
    CHECK(nested(16, 0) == 2 && events == 3431);
    events = 0;
    int value = ({ int x DROP(note) = 4; x++; });
    CHECK(value == 4 && events == 5);
    events = 0;
    Triple t = snapshot(9);
    CHECK(t.a == 9 && t.b == 10 && t.c == 11 && events == 1);
    events = 0;
    finish(1);
    finish(0);
    CHECK(events == 212);
    events = 0;
    int pass = 0;
again:
    {
        int mark DROP(note) = ++pass;
        if (pass < 3) goto again;
    }
    CHECK(events == 123);
    return 0;
}
