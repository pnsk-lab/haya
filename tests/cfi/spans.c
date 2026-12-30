/* The unreachable helper cannot be resolved or assembled. Its call
   lives at a label and survives simple AST-level fallthrough folding. */
extern void must_disappear(void);
volatile int sum;

__attribute__((noinline)) int add_until(int x, int stop) {
    static void *const table[] = { &&plus, &&minus };
    if (x <= 0) return x;
    int y = 0;
    do {
        goto *table[(unsigned)x & 1];
    unused:
        must_disappear();
#ifdef TEXT
        __asm__ volatile ("not_an_instruction");
#endif
        goto done;
    plus:
        y += x;
        if (x == stop) break;
        continue;
    minus:
        y -= x;
        if (x == stop) break;
    } while (--x);
done:
    sum += y;
    return y;
}

int main(void) {
    int total = 0;
    for (int i = 0; i <= 96; i++) {
        int answer = 0;
        for (int j = i; j > 0; j--) {
            answer += (j & 1) ? -j : j;
            if (j == (i & 7)) break;
        }
        if (add_until(i, i & 7) != answer) return 1;
        total += answer;
    }
    return sum != total;
}
