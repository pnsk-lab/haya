/* Pure selectors can be evaluated on constant inputs. Taking the address
   of a member still needs the real object, and no effect may disappear. */
#ifdef __OPTIMIZE__
extern void bad_selection(void);
#else
static void bad_selection(void) {}
#endif
#define INLINE static inline __attribute__((always_inline))

struct Row { unsigned char kind; signed short delta; unsigned long value; };
static const struct Row low[] = {{3, -4, 5}, {7, 8, 9}};
static const struct Row high[] = {{12, 0, 100}, {16, -300, 101}};
static struct Row changing[] = {{19, 17, 1}};
static int calls;

INLINE const struct Row *select_row(unsigned char id) {
    do {
        if (sizeof(low) / sizeof(low[0]) != 2)
            bad_selection();
    } while (0);
    if (id >= 1 && id <= 2)
        return &low[id - 1];
    if (id >= 32 && id <= 33)
        return &high[id - 32];
    return (const struct Row *)0;
}

INLINE const struct Row *observe(int n) {
    calls += n;
    return &high[1];
}

INLINE const struct Row *mutable_view(int id) {
    return &changing[id];
}

INLINE const struct Row *guard(int id) {
    if (id < 3 || ++calls)
        return &low[1];
    return &high[0];
}

int main(void) {
    if (select_row(1)->delta != -4 || select_row(2)->kind != 7 ||
        select_row(32)->value != 100 || select_row(33)->delta != -300 ||
        guard(1)->kind != 7)
        bad_selection();
    if (calls || &select_row(33)->delta != &high[1].delta)
        return 1;
    if (observe(4)->value != 101 || calls != 4)
        return 2;
    if (guard(10)->delta != 8 || calls != 5)
        return 3;
    int at = 0;
    if (select_row(++at)->kind != 3 || at != 1)
        return 4;
    if (mutable_view(0)->value != 1)
        return 5;
    changing[0].value = 77;
    if (mutable_view(0)->value != 77)
        return 6;
    return 0;
}
