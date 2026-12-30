#ifndef HAYA_TEST_REALMODE_ABI_H
#define HAYA_TEST_REALMODE_ABI_H

typedef unsigned long long Word;
typedef struct { unsigned char bytes[5]; } Key;
typedef struct { Word value; Key key; int sum; } Reply;
typedef Word __attribute__((regparm(3))) Transform(unsigned, Word);

Transform transform;
Word combine(Key key, Word value, signed char delta, unsigned short count);
Reply collect(int seed, ...);
signed char narrow(Reply reply);

#endif
