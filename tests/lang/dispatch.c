#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

/* A switch can enter the middle of a nested loop. Count is positive. */
static void copy(int *dst, const int *src, int count)
{
    int blocks = (count + 3) / 4;
    switch (count % 4) {
    case 0:
        do {
            *dst++ = *src++;
            /* fall through */
    case 3: *dst++ = *src++;
            /* fall through */
    case 2: *dst++ = *src++;
            /* fall through */
    case 1: *dst++ = *src++;
        } while (--blocks);
    }
}

int main(void)
{
    int src[17];
    for (int i = 0; i < 17; ++i) src[i] = i + 1;
    for (int n = 1; n <= 17; ++n) {
        int dst[18] = { 0 };
        copy(dst, src, n);
        for (int j = 0; j < n; ++j) CHECK(dst[j] == j + 1);
        CHECK(dst[n] == 0);
    }
    return 0;
}
