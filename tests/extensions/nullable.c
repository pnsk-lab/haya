/* The callee is intentionally unavailable in optimized builds. */
#ifdef __OPTIMIZE__
extern int absent(void);
#else
static int absent(void) { __builtin_trap(); }
#endif
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int seen, cell = 17;

static int *replacement(void) {
    seen += 100;
    return &cell;
}

int disabled(int jump) {
    int *p = 0 ? replacement() : (++seen, (void *)0);
    _Bool charged = 0;
    if (p) {
        if (absent()) goto end;
        charged = 1;
    }
    if (jump) goto end;
    ++seen;
end:
    if (p && !charged) return absent();
    if (charged) return absent();
    return seen;
}

int bypass(int jump) {
    int *p = &cell;
    if (jump) goto join;
    p = 0;
join:
    if (p) return *p;
    return 0;
}

int entered(int jump) {
    int result = 0;
    int *p = 0;
    if (jump) goto inside;
    if (p) {
inside:
        result = 3;
    }
    return result;
}

static void set(int **p) { *p = &cell; }

int alias(int choice) {
    int *p = (void *)0;
    if (choice) set(&p);
    return p ? *p : 1;
}

int many(int n) {
    int *p = (void *)0;
    int result = 0;
    for (int i = 0; i < n; ++i) {
        if (p) result += *p;
        p = &cell;
    }
    return result;
}

int dynamic(int x) {
    int *p = x ? &cell : (void *)0;
    int result = 0;
    if (p) result = *p;
    return result;
}

int main(void) {
    CHECK(disabled(0) == 2 && disabled(1) == 3);
    CHECK(bypass(1) == 17 && bypass(0) == 0);
    CHECK(entered(1) == 3 && entered(0) == 0);
    CHECK(alias(1) == 17 && alias(0) == 1);
    CHECK(many(4) == 51 && many(1) == 0);
    CHECK(dynamic(1) == 17 && dynamic(0) == 0);
    return 0;
}
