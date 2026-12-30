#include "abi.h"

int main(void) {
    Reply original = { 0x12345678ffffffffULL, {{ 1, 2, 3, 4, 5 }}, -7 };
    Transform *volatile callback = transform;
    Word v = callback(0x12345678u, original.value);
    if (v != 0xffffffffULL)
        return 1;
    if (combine(original.key, v, -8, 60000) != v + 59998)
        return 2;
    Reply r = collect(17, original, 0x100000003ULL, 25);
    if (r.value != 0x1234567a00000002ULL || r.sum != 21)
        return 3;
    if (r.key.bytes[4] != 22 || original.key.bytes[4] != 5)
        return 4;
    if (narrow(r) != -79)
        return 5;
    return 0;
}
