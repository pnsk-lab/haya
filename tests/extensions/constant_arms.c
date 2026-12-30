/* A missed constant leaves an unresolved reference in optimized builds. */
#ifdef __OPTIMIZE__
extern void unexpected_arm(void);
#else
static void unexpected_arm(void) { __builtin_trap(); }
#endif
#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

#define WIDTH(type) ({                                      \
    const int result = ({                                   \
        int code = -1;                                      \
        if (sizeof(type) == 1) code = 0;                    \
        else if (sizeof(type) == 2) { code = 1; }           \
        else if (sizeof(type) == 4) code = 2;               \
        else if (sizeof(type) == 8) code = 3;               \
        code;                                               \
    });                                                     \
    if (result < 0) unexpected_arm();                       \
    result;                                                 \
})

static volatile int visits;

static int effects(int flag) {
    int x = -1;
    if (!0)
        x = (++visits, 23);
    if (x != 23)
        unexpected_arm();
    if ((++visits, flag))
        return x + 7;
    return x - 9;
}

static int by_label(int choice) {
    int x = 0;
    if (choice)
        goto inside;
    if (1)
        x = 17;
    else if (0) {
inside:
        x = 33;
    }
    return x;
}

static int by_case(int choice) {
    int x = 0;
    switch (choice) {
    case 0:
        if (0) {
        case 1:
            x = 45;
        } else {
            x = 19;
        }
    }
    return x;
}

int main(void) {
    CHECK(WIDTH(char) == 0 && WIDTH(short) == 1);
    CHECK(WIDTH(int) == 2 && WIDTH(long long) == 3);
    CHECK(effects(0) == 14 && effects(1) == 30 && visits == 4);
    CHECK(by_label(0) == 17 && by_label(1) == 33);
    CHECK(by_case(0) == 19 && by_case(1) == 45 && by_case(2) == 0);
    return 0;
}
