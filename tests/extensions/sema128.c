/* Both words contribute to the truth value. The source type determines
   the high word of a widening conversion. */
typedef signed __int128 I;
typedef unsigned __int128 U;

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
#define HIGH ((U)1 << 64)
#define LOW 0xffffffffffffffffULL

_Static_assert((I)LOW > 0 && (U)LOW == HIGH - 1, "zero extension");
_Static_assert(((U)(long)-1 >> 64) == LOW, "sign extension");
_Static_assert(((U)(I)(HIGH + 3) >> 64) == 1, "preserve high word");
_Static_assert((_Bool)HIGH && !((U)0) && HIGH != 0, "truth");
_Static_assert(_Generic(1 ? (U)0 : (int *)0, int *: 1, default: 0), "null pointer");

int main(void) {
    volatile unsigned long long word = LOW;
    volatile long negative = -1;
    U high = (U)word + 1;
    I signed_high = (I)high;
    CHECK(high == HIGH && (unsigned long)high == 0);
    CHECK((U)negative == ~(U)0);
    CHECK(signed_high > word && -signed_high < negative);
    CHECK((I)word == signed_high - 1);
    CHECK((high | 7) == high + 7 && (high & word) == 0);

    int side = 0;
    CHECK(high && !(!high));
    CHECK((high || ++side) && side == 0);
    CHECK(!(high - high) && !((high - high) && ++side) && side == 0);
    CHECK((high ? 6 : 7) == 6);
    CHECK((high ?: 9) == HIGH);

    volatile U count = 73;
    U value = 5;
    value <<= count;
    CHECK(value == ((U)5 << 73));
    CHECK((value >> count) == 5);
    count = 3;
    unsigned narrow = 7;
    narrow <<= count;
    CHECK(narrow == 56 && (narrow >> count) == 7);

    U x = word;
    CHECK(x++ == LOW && x == HIGH);
    CHECK((x += 4) == HIGH + 4);
    CHECK((x ^= HIGH) == 4);
    CHECK((x *= high) == 4 * HIGH);
    CHECK((x -= 2) == 4 * HIGH - 2);

    int data[] = {11, 22, 33, 44};
    I index = 2;
    int *p = data + index;
    CHECK(*p == 33 && p[(I)negative] == 22);
    CHECK(index[data] == 33);
    p -= index--;
    CHECK(p == data && index == 1);

    struct flags { U a : 5; I b : 7; } flags = { 31, -31 };
    CHECK(flags.a++ == 31 && flags.a == 0);
    CHECK((flags.b += 8) == -23 && flags.a == 0);
    struct words { U high : 64; I low : 64; } pair = { LOW, -1 };
    _Static_assert(_Generic(pair.high, unsigned long: 1, default: 0), "LP64 field");
    CHECK(pair.high++ == LOW && pair.high == 0 && pair.low == -1);
    return 0;
}
