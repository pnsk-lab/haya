int probe(int);

int main(void) {
    _Alignas(8) volatile long long x = 41;
    return ((unsigned)&x & 7) || probe((int)x) != 41;
}
