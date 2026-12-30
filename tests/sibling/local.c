static __attribute__((noinline)) int calc(int a, int b, int c, int d) {
    return a + b * 2 - c * 3 + d * 4;
}

int forward(int a, int b, int c, int d) { return calc(a, b, c, d); }

#ifndef CODE16
void _start(void) {
    int status = forward(1, 2, 3, 4) != 12;
    __asm__ volatile ("int $0x80" :: "a"(1), "b"(status));
}
#endif
