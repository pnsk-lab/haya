#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unwind.h>

extern int deep(int);
extern int leaf(int);
extern int red(int);
void *expect[6];

static _Unwind_Reason_Code frame(struct _Unwind_Context *ctx, void *data) {
    int i = (*(int *)data)++;
    if (i == 0) return _URC_NO_REASON; /* probe */
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc != (uintptr_t)expect[i-1]) {
        fprintf(stderr, "frame %d: expected %p, got %p\n", i, expect[i-1], (void *)pc);
        exit(1);
    }
    if (i <= 3) {
        for (int r = 3; r <= 15; r = r == 3 ? 12 : r+1) {
            unsigned long wanted = i * (r == 3 ? 10 : 100) + r;
            unsigned long got = _Unwind_GetGR(ctx, r);
            if (got != wanted) {
                fprintf(stderr, "frame %d, reg %d: expected %lu, got %lu\n", i, r, wanted, got);
                exit(1);
            }
        }
    }
    return i == 6 ? _URC_END_OF_STACK : _URC_NO_REASON;
}

__attribute__((noinline)) int probe(void) {
    int frames = 0;
    expect[0] = __builtin_return_address(0);
    _Unwind_Backtrace(frame, &frames);
    if (frames != 7) {
        fprintf(stderr, "only %d frames seen\n", frames);
        exit(1);
    }
    return 27;
}

int main(void) {
    for (int n = 1; n <= 400; n += 17)
        if (deep(n) != 42 + 4*n + 2*n*n || leaf(n) != n+1 || red(n) != n % 256)
            return 1;
    return 0;
}
