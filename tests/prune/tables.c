/* Private callback tables should keep exactly the reachable functions.
   This exercises both uncalled headers and stubs discarding table addresses. */
typedef int (*Callback)(void);
struct dispatch { Callback run; };
extern int missing_callback(void);

static int dead(void) { return missing_callback(); }
static const struct dispatch disabled;
static const struct dispatch unused_table = { dead };
static const Callback unused_array[] = { dead };
static const Callback unused_matrix[][1] = {{ dead }};

static inline void *error_pointer(long error) { return (void *)error; }
static inline int *unavailable(const struct dispatch *ops) {
    return error_pointer(-5);
}

static int count;
static volatile int observed;
static __attribute__((noinline)) int check(int n) {
    ++count;
    return (observed = n);
}
static inline int disabled_feature(int n) { return 0; }
static inline int eligible(int n) { return disabled_feature(check(n)); }

/* The disabled path is unevaluated, even if it includes a statement
   expression. The caller's arguments still run exactly once. */
static inline int skip_or(int n) {
    return !disabled_feature(0) || ({ ++observed; n; });
}
static inline int skip_and(int n) {
    return disabled_feature(0) && check(n);
}
static inline int skip_choice(int n) {
    return disabled_feature(0) ? check(n) : 0;
}
static inline int dynamic_or(int n) {
    return n || check(9);
}

static int live(void) { return 42; }
static const struct dispatch used_table __attribute__((used)) = { live };
static const struct dispatch named_table asm("named_callback") = { live };
static const struct dispatch metadata __attribute__((section("haya_table"))) = { live };
static const struct dispatch alias_target = { live };
extern const struct dispatch table_alias __attribute__((alias("alias_target")));
static const struct dispatch table = { live };
const struct dispatch *exported = &table;

#ifdef RAW
/* Name one table before its declaration and a second in raw inline asm.
   Neither table has a C-level reference. */
asm(".data\n.globl raw_target\nraw_target: .quad asm_table\n.text");
extern const struct dispatch *raw_target;
static const struct dispatch asm_table = { live };
static const struct dispatch inline_table = { live };
#endif

static int exercise(void) {
    if (unavailable(&disabled) != (int *)-5L) return 1;
    int i = 0;
    for (int n = 0; n < 5; ++n)
        if (n && eligible(++i)) return missing_callback();
    if (i != 4 || count != 4 || observed != 4) return 2;
    if (!skip_or(++i) || skip_and(++i) || skip_choice(++i))
        return missing_callback();
    if (i != 7 || count != 4 || observed != 4) return 5;
    if (!dynamic_or(observed) || count != 4) return 6;
    if (!dynamic_or(0) || count != 5 || observed != 9) return 7;
    if (table_alias.run() != 42 || exported->run() != 42) return 3;
#ifdef RAW
    Callback f;
    asm volatile("movq inline_table(%%rip), %0" : "=r"(f));
    if (raw_target->run() != 42 || f() != 42) return 4;
#endif
    return 0;
}
static const struct dispatch disabled = { dead };
int main(void) { return exercise(); }
