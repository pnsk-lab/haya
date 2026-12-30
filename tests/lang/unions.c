#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

struct Number { int kind; long value; };
struct Text { int kind; const char *text; };
union Item { struct Number number; struct Text string; };

static long inspect(union Item item)
{
    /* The two structures share their initial int member. */
    if (item.number.kind == 1) return item.number.value;
    return item.string.text[0];
}

int main(void)
{
    union Item a = { { 1, 5000000000L } };
    union Item b = { .string = { 2, "hello" } };
    CHECK(inspect(a) == 5000000000L && inspect(b) == 'h');
    union Item c = b;
    CHECK(c.number.kind == 2 && c.string.text[1] == 'e');
    c = a;
    CHECK(c.string.kind == 1 && c.number.value == 5000000000L);
    c.number.value += 1;
    CHECK(c.number.value == 5000000001L && a.number.value == 5000000000L);
    return 0;
}
