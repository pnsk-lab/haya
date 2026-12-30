#ifndef TEST_TLS_STATE_H
#define TEST_TLS_STATE_H

typedef struct {
    int *anchor;
    int value;
} Record;

extern int anchor;
_Alignas(64) extern _Thread_local Record record;
_Alignas(128) extern _Thread_local unsigned char scratch[259];
int *value_address(void);
int advance(void);

#endif
