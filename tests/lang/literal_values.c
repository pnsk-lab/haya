#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define IS(x, T) _Generic((x), T: 1, default: 0)

/* Adjacent ordinary tokens adopt the prefix, including numeric escapes. */
static const unsigned short utf16[] = "A" u"\U0001F642" "\0" "\x1234";
static const unsigned int utf32[] = U"\u03A9" "あ" "\U0001F642";
static const int wide[] = "あ" L"B" "\U0001F642";
static const unsigned char bytes[] = u8"\u00E9" "\U0001F642" "\xFF";

int main(void)
{
    CHECK(IS(2147483648, long));
    CHECK(IS(0x80000000, unsigned int));
    CHECK(IS(037777777777, unsigned int));
    CHECK(IS(0xffffffffL, long));
    CHECK(IS(4294967296U, unsigned long));
    CHECK(IS(0xffffffffffffffffl, unsigned long));
    CHECK(IS(0xffffffffffffffffLL, unsigned long long));
    CHECK(IS(18446744073709551615uLL, unsigned long long));
    CHECK(IS(u'\u03A9', unsigned short) && u'\u03A9' == 0x3a9);
    CHECK(IS(U'\U0001F642', unsigned int) && U'\U0001F642' == 0x1f642);
    CHECK(IS(L'あ', int) && L'あ' == 0x3042);
    CHECK(sizeof utf16 == 12 && utf16[0] == 'A');
    CHECK(utf16[1] == 0xd83d && utf16[2] == 0xde42);
    CHECK(utf16[3] == 0 && utf16[4] == 0x1234 && utf16[5] == 0);
    CHECK(sizeof utf32 == 16 && utf32[0] == 0x3a9 && utf32[1] == 0x3042);
    CHECK(utf32[2] == 0x1f642 && utf32[3] == 0);
    CHECK(sizeof wide == 16 && wide[0] == 0x3042 && wide[1] == 'B');
    CHECK(wide[2] == 0x1f642 && wide[3] == 0);
    CHECK(sizeof bytes == 8 && bytes[0] == 0xc3 && bytes[1] == 0xa9);
    CHECK(bytes[2] == 0xf0 && bytes[3] == 0x9f);
    CHECK(bytes[4] == 0x99 && bytes[5] == 0x82);
    CHECK(bytes[6] == 0xff && bytes[7] == 0);
    return 0;
}
