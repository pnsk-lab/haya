/* Unused header helpers cannot introduce a dependency on an optional API.
   Mutually recursive helpers are kept when reached through an initializer. */
extern void optional_api(void);
static inline void unused(void) { optional_api(); }
static inline void also_unused(void) { unused(); }

static inline int odd(int);
static inline int even(int x) { return !x || odd(x - 1); }
static inline int odd(int x) { return x && even(x - 1); }
static inline int forward(int x) { return odd(x); }
static inline int previous(int x) { return x + 1; }
static int previous(int);
static int (*check)(int) = forward;

inline int complement(int x) { return 1 - x; }
extern int complement(int);

int main(void) {
    for (int i = 0; i < 33; i++) {
        if (check(i) != (i & 1)) return 1;
        if (even(previous(i)) != complement(even(i))) return 2;
    }
    return 0;
}
