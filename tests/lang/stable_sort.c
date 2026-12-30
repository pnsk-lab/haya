#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

typedef struct { int key, order; } Item;

static void sort(Item items[], int length)
{
    for (int i = 1; i < length; ++i) {
        Item pending = items[i];
        int j = i;
        while (j > 0 && items[j - 1].key > pending.key) {
            items[j] = items[j - 1];
            --j;
        }
        items[j] = pending;
    }
}

int main(void)
{
    enum { N = 61 };
    Item data[N];
    int seen[N] = { 0 };
    for (int i = 0; i < N; ++i) {
        data[i].key = (i * 7) % 13 - 6;
        data[i].order = i;
    }
    sort(data, N);
    for (int i = 0; i < N; ++i) {
        int k = data[i].order;
        CHECK(0 <= k && k < N && !seen[k]);
        seen[k] = 1;
        CHECK(data[i].key == (k * 7) % 13 - 6);
        if (i) {
            CHECK(data[i - 1].key <= data[i].key);
            if (data[i - 1].key == data[i].key)
                CHECK(data[i - 1].order < k);
        }
    }
    return 0;
}
