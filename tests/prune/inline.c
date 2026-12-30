/* Metadata belongs to a function body, even when only an inlined copy
   survives. An initializer can release another callback and its metadata. */
typedef int (*callback)(void);
#define HOOK(name, fn) static callback name __attribute__((used,section("haya_hooks"))) = fn
#define INLINE static inline __attribute__((always_inline))

extern int absent(void);
static inline int dead(void) {
    HOOK(unwanted, absent);
    return 1;
}
INLINE int dead_always(void) {
    HOOK(unwanted2, absent);
    return dead();
}

static int leaf(void) { return 1; }
static int middle(void) {
    HOOK(next, leaf);
    return 2;
}
static int addressed(void) { return 4; }
static int forced(void) { return 8; }
static int ordinary(void) { return 16; }

INLINE void install(void) { HOOK(first, middle); }
INLINE int wrapper(void) { install(); return 5; }
static inline int by_pointer(void) { HOOK(pointer, addressed); return 7; }
static inline int constant(void) { HOOK(hook, ordinary); return 3; }
static __attribute__((used)) int pinned(void) {
    if (0) { HOOK(force, forced); }
    return 11;
}

callback invoke = by_pointer;
extern callback __start_haya_hooks[], __stop_haya_hooks[];

int main(void) {
    if (wrapper() + wrapper() + invoke() + constant() != 20)
        return 1;
    int count = 0, flags = 0;
    for (callback *p = __start_haya_hooks; p != __stop_haya_hooks; p++) {
        flags |= (*p)();
        count++;
    }
    return count != 5 || flags != 31;
}
