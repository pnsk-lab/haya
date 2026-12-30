int increment(int n) {
    return n + 1;
}

int combine(int n) {
    volatile int value;
    value = n;
#line 12031 "generated/multiply.c"
    value *= 7;
#line 81 "generated/finish.c"
    return value;
}
