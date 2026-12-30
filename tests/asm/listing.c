/* Exercise full and partial .byte rows, a zero run, high bits, indexed
   addresses, and offsets on both sides of the base register. */
static volatile unsigned char table[] = {
    0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 255, 16, 0, 0, 0, 0, 0, 0, 128
};
static unsigned long load(unsigned long *p, int i) {
    return p[i - 1] + p[i + 1] + 0xfedcba9876543210UL;
}
int main(void) {
    unsigned long words[] = { 3, 7, 11 };
    for (int i = 0; i < 11; i++)
        if (table[i] != i) return 1;
    for (int i = 13; i < 19; i++)
        if (table[i]) return 2;
    return table[11] != 255 || table[12] != 16 || table[19] != 128 ||
           load(words, 1) != 0xfedcba987654321eUL;
}
