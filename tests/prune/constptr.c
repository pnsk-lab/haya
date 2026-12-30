static int words[] = { 7, 11, 13, 17 };

const char *message(int ok) {
    static const char *const fallback = "unknown";
    static char good[] = "ok";
    static char *const success = good;
    return ok ? success : fallback;
}

int *entry(void) {
    static int *const item = words + 2;
    return item;
}

#ifdef STORAGE
int *const exported = words;
extern int *const alias __attribute__((alias("exported")));

int *const *slot(void) {
    static int *const saved = words + 1;
    return &saved;
}

const int *change(int offset) {
    static const int *ptr = words;
    const int **via = &ptr;
    *via = words + offset;
    return ptr;
}

int *observe(void) {
    static int *const volatile observed = words + 3;
    return observed;
}
#endif

int main(void) {
    if (message(0)[1] != 'n' || message(1)[0] != 'o') return 1;
    if (entry() != words + 2 || *entry() != 13) return 2;
    *entry() = 19;
    if (words[2] != 19) return 3;
#ifdef STORAGE
    if (&alias != &exported || alias != words) return 4;
    if (slot() != slot() || **slot() != 11) return 5;
    if (change(2) != entry() || *change(1) != 11) return 6;
    if (observe() != words + 3) return 7;
#endif
    return 0;
}
