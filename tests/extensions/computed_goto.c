#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

/* The static table refers to forward labels and aliases one entry. */
static int interpret(const unsigned char *pc)
{
    static void *const dispatch[] = { &&finish, &&add, &&twice, &&add };
    _Static_assert(_Generic(&&finish, void *: 1, default: 0), "label address");
    int value = 1;
    goto *dispatch[*pc++];
add:
    value += *pc++;
    goto *dispatch[*pc++];
twice:
    value *= 2;
    goto *dispatch[*pc++];
finish:
    return dispatch[3] == &&add ? value : -1;
}

static int choose(int upper)
{
    typedef int low; /* labels have a separate namespace */
    low result = 0;
    void *target = upper ? &&high : &&low;
    if (upper && target != &&high) return -1;
    goto *target;
low:
    return 7;
high:
    ++result;
    if (result < 3) goto *&&high;
    return result;
}

/* The same macro expands twice without colliding with the outer label. */
#define STEP(op) do {                  \
    __label__ finish;                  \
    goto *&&finish;                    \
    return -1;                         \
finish:                                \
    value op;                          \
} while (0)

static int nested(void)
{
    int value = 1;
    void *outside = &&finish;
    STEP(+= 2);
    STEP(*= 3);
    goto *outside;
finish:
    return value;
}

static int labeled_result(int pick)
{
    return ({
        __label__ done, alias;
        int value = 40 + pick;
        goto *(pick ? &&done : &&alias);
        value = -1;
done:
alias:
        value + 2;
    });
}

static int relative(int pick)
{
    long offsets[] = { &&first - &&base, &&second - &&base };
    goto *(&&base + offsets[pick]);
base:
    return -1;
first:
    return 5;
second:
    return 8;
}

static int label_attributes(int value)
{
    if (!value) goto done;
again: __attribute__((__unused__))
    value++;
done: __attribute__((cold))
    __asm__ volatile ("");
    return value;
}

/* An uncalled inline function must not leave unresolved label references
   behind in a static table when function emission is deferred. */
static inline int unused_dispatch(void)
{
    static void *const entry = &&end;
    goto *entry;
end:
    return 0;
}

int main(void)
{
    const unsigned char program[] = { 1, 7, 2, 3, 4, 2, 0 };
    CHECK(interpret(program) == 40);
    CHECK(interpret(program + 3) == 10);
    CHECK(choose(0) == 7 && choose(1) == 3);
    CHECK(nested() == 9);
    CHECK(labeled_result(0) == 42 && labeled_result(1) == 43);
    CHECK(relative(0) == 5 && relative(1) == 8);
    CHECK(label_attributes(0) == 0 && label_attributes(4) == 5);
    return 0;
}
