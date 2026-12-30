#include <string.h>

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)

typedef unsigned __int128 Wide;
typedef struct { struct { unsigned words[2]; } raw; } Lock;
typedef struct {
    char name[7];
    unsigned id : 9;
    unsigned enabled : 1;
    const int *data;
} Entry;

static int numbers[] = { 10, 20, 30 };
static Entry flags = { .id = (unsigned){ 267 }, .enabled = (unsigned){ 1 } };
static Wide constants[] = {
    (Wide)1 << 127,
    ((Wide)0x8123456789abcdefUL << 64) | 0xfedcba9876543210UL,
    (Wide)0xffffffffffffffffUL,
    -1
};
static __int128 negative = -((__int128)1 << 112) + 7;

static unsigned advance(void)
{
    static struct {
        Lock lock;
        Entry entry;
        unsigned count;
    } state = {
        .lock = (Lock){ .raw = {} },
        .entry = (Entry){ "cache", 313, 1, numbers + 2 },
        .count = (unsigned){ 4 }
    };
    if (state.lock.raw.words[1] || state.entry.id != 313 || !state.entry.enabled ||
        state.entry.name[4] != 'e' || state.entry.name[6] || *state.entry.data != 30)
        return 0;
    return ++state.count;
}

/* A compound literal whose address is taken in an ordinary expression
   must still provide a fresh object in each active invocation. */
static int separate(int *outer)
{
    int *p = &(int){ 17 };
    if (!outer)
        return separate(p);
    *p = 33;
    return p != outer && *outer == 17;
}

int main(void)
{
    static int *p = (int *){ &numbers[1] };
    static const Wide dense[] = (Wide[]){ [0 ... 95] = ((Wide)1 << 100) | 4 };
    unsigned long words[8];
    CHECK(advance() == 5 && advance() == 6);
    CHECK(*p == 20 && separate(0));
    CHECK(flags.id == 267 && flags.enabled == 1 && !flags.data);
    CHECK(sizeof dense == 96 * 16);
    memcpy(words, constants, sizeof words);
    CHECK(words[0] == 0 && words[1] == 0x8000000000000000UL);
    CHECK(words[2] == 0xfedcba9876543210UL && words[3] == 0x8123456789abcdefUL);
    CHECK(words[4] == ~0UL && !words[5] && words[6] == ~0UL && words[7] == ~0UL);
    memcpy(words, &negative, 16);
    CHECK(words[0] == 7 && words[1] == 0xffff000000000000UL);
    memcpy(words, &dense[53], 16);
    CHECK(words[0] == 4 && words[1] == 1UL << 36);
    return 0;
}
