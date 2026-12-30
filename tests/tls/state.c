#include "state.h"

int anchor = 9;
_Alignas(64) _Thread_local Record record = { &anchor, 17 };
_Alignas(128) _Thread_local unsigned char scratch[259];
static _Thread_local int cookie = 5;

int *value_address(void) {
    return &record.value;
}

int advance(void) {
    extern _Thread_local int ticket;
    static _Thread_local int visits;
    cookie += 2;
    record.value += ticket;
    scratch[258] = scratch[0] + 1;
    return 100 * ++visits + cookie;
}
