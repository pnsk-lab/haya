#include <stdarg.h>

struct Result { long value[3]; };
typedef struct Result (*Callback)(int, int, int, int, int, int, int, int);

static struct Result combine(int a, int b, int c, int d, int e, int f, int g, int h) {
    struct Result result = {{a + 10*b + 100*c, d + 10*e + 100*f, g + 10*h}};
    return result;
}

static Callback volatile callbacks[] = {combine};
int invoke(Callback f) {
    /* Six GP registers including the return pointer, then stack arguments. */
    struct Result a = f(1,2,3,4,5,6,7,8);
    struct Result b = callbacks[0](8,7,6,5,4,3,2,1);
    return a.value[0] != 321 || a.value[1] != 654 || a.value[2] != 87 ||
           b.value[0] != 678 || b.value[1] != 345 || b.value[2] != 12;
}

#if defined(__x86_64__)
static double sum(int n, ...) {
    va_list ap;
    va_start(ap, n);
    double answer = 0;
    for (int i = 0; i < n; i++) answer += va_arg(ap, double);
    va_end(ap);
    return answer;
}
int check_al(double (*f)(int, ...)) {
    /* The low byte of RAX tells the callee whether to save SSE args. */
    _Alignas(64) volatile long guard = 17;
    return f(9, 1.,2.,3.,4.,5.,6.,7.,8.,9.) != 45. || guard != 17;
}
#endif

int jump(int which) {
    static void *labels[] = { &&left, &&right };
    volatile unsigned long words[2];
    words[0] = 100;
    words[1] = 200;
    /* A leaf must keep its red-zone storage safe across an internal CALL. */
    goto *labels[which];
left:
    return words[0] + words[1];
right:
    return words[0] - words[1];
}

int main(void) {
    if (invoke(combine)) return 1;
    if (jump(0) != 300 || jump(1) != -100) return 2;
#if defined(__x86_64__)
    if (check_al(sum)) return 3;
#endif
    return 0;
}
