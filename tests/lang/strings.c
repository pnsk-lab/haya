#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static const char title[] = "ha" "ya";
static const char exact[3] = "abc";
static const char with_zero[] = "a\0bc";

static unsigned length(const char *s)
{
    const char *p = s;
    while (*p) ++p;
    return (unsigned)(p - s);
}

int main(void)
{
    CHECK(sizeof title == 5 && length(title) == 4);
    CHECK(title[1] == 'a' && title[2] == 'y' && title[4] == 0);
    CHECK(sizeof exact == 3 && exact[2] == 'c');
    CHECK(length(with_zero) == 1 && sizeof with_zero == 5);
    CHECK(with_zero[2] == 'b' && with_zero[4] == 0);
    char local[6] = { "xy" };
    CHECK(local[0] == 'x' && local[1] == 'y');
    CHECK(local[2] == 0 && local[5] == 0);
    local[0] = 'X';
    CHECK(*local == 'X');

    const char *s = "\1012" "\x42" "F" "\\\"";
    CHECK(length(s) == 6);
    CHECK(s[0] == 'A' && s[1] == '2' && s[2] == 'B' && s[3] == 'F');
    CHECK(s[4] == '\\' && s[5] == '"');
    CHECK(sizeof("") == 1 && ""[0] == 0);
    CHECK(sizeof("a" "bc") == 4 && "abcd"[3] == 'd');
    CHECK(__func__[0] == 'm' && __func__[3] == 'n' && __func__[4] == 0);
    return 0;
}
