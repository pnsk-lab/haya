/* Executable definitions of these names may interpose on the DSO. */
int shared_count = 11;
int add_one(int n) { return n + 1; }
_Thread_local int ticket = 19;

/* These must remain private even in a process that exports the same names. */
__attribute__((visibility("hidden"))) int hidden_count = 31;
static _Thread_local int visits;
static const int bias = 7;
_Alignas(64) _Thread_local int total = 23;

/* Missing hidden weak symbols bind to zero even if the client exports
   definitions with the same names. */
extern int private_data __attribute__((weak, visibility("hidden")));
extern int private_hook(int) __attribute__((weak, visibility("hidden")));
extern int optional(int) __attribute__((weak));
int optional_result(int n) {
    if (private_hook) return private_hook(n);
    if (&private_data) {
#ifdef LISTING
        int value;
        __asm__("movl %1, %0" : "=r"(value) : "m"(private_data));
        return value;
#else
        return private_data;
#endif
    }
    if (optional)
        return optional(n);
    return -1;
}

int *const public_counter = &shared_count;
int *const named __attribute__((section(".ops"))) = &shared_count;
int (*const dispatch[])(int) = { add_one };
int *counter(void) { return &shared_count; }
int *thread_counter(void) { return &total; }
int *thread_ticket(void) { return &ticket; }

int evaluate(int n) {
    int actual;
#ifdef LISTING
    __asm__("movl %1, %0" : "=r"(actual) : "m"(shared_count));
#else
    actual = shared_count;
#endif
    if (actual != *public_counter || *named != actual || dispatch[0] != add_one ||
        dispatch[0](n) != add_one(n))
        return -1;
    return actual + hidden_count + bias + add_one(n);
}

int advance(void) {
    total += ticket;
    return 100 * ++visits + total;
}
