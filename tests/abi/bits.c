#include "check.h"

typedef struct {
    unsigned int key : 3;
    signed int bias : 10;
    unsigned int count : 19;
    unsigned int hi : 12;
    unsigned int : 0;
    unsigned int tail : 7;
} Flags;
typedef struct {
    unsigned char magic;
    unsigned int mode : 4;
    signed int delta : 11;
    _Bool enabled : 1;
    unsigned char suffix;
} Record;

Flags invert(Flags);
int update(Record *);

#ifdef ABI_CALLER
int main(void)
{
    CHECK(sizeof(Flags) == 12 && sizeof(Record) == 4);
    Flags f = { 5, -377, 456789, 3988, 127 };
    Flags result = invert(f);
    CHECK(result.key == 2 && result.bias == 377 && result.count == 456788);
    CHECK(result.hi == 3989 && result.tail == 126);
    CHECK(f.key == 5 && f.bias == -377);
    Record r = { 0x9a, 11, -987, 1, 0xab };
    CHECK(update(&r) == 1);
    CHECK(r.magic == 0x9a && r.mode == 3 && r.delta == 987);
    CHECK(!r.enabled && r.suffix == 0xab);
    return 0;
}
#else
Flags invert(Flags f)
{
    f.key ^= 7;
    f.bias = -f.bias;
    f.count--;
    f.hi++;
    f.tail--;
    return f;
}

int update(Record *r)
{
    if (r->magic != 0x9a || r->mode != 11 || r->delta != -987 ||
        !r->enabled || r->suffix != 0xab)
        return 0;
    r->mode = 3;
    r->delta = -r->delta;
    r->enabled = 0;
    return 1;
}
#endif
