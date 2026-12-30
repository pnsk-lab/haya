/* Exercise data, GOT, TLS and loader arrays after applying the load bias.
   The weak symbol has a live PLT call but may resolve to null. */
#include <stdio.h>

extern const unsigned char __ehdr_start[];
extern int absent(int) __attribute__((weak));
static int plus(int n) { return n + 1; }

int values[] __attribute__((aligned(16384))) = { 7, 17, 23 };
int *const chosen = values + 2;
const unsigned char *header = __ehdr_start;
static int (*call)(int) = plus;
static int (*optional)(int) = absent;
static int (*report)(const char *) = puts;
static _Thread_local int *thread_data = &values[1];
static int state;

__attribute__((constructor)) static void start(void) {
    state = call(*chosen + *thread_data);
}

__attribute__((destructor)) static void done(void) {
    if (state == 42)
        report("done");
}

int main(void) {
    if (state != 41 || header != __ehdr_start || header[0] != 127 || header[1] != 'E')
        return 1;
    if (chosen != values + 2 || thread_data != values + 1 || (unsigned long)values % 16384)
        return 2;
    if (call != &plus || report != &puts || optional != absent)
        return 3;
    if (absent)
        return absent(5);
    if (optional)
        return 4;
    state = call(state);
    report("pass");
    return 0;
}
