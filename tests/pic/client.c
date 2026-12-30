#include <pthread.h>
#include <stdint.h>

extern int shared_count;
extern _Thread_local int total, ticket;
extern int *const public_counter;
extern int (*const dispatch[])(int);
int *counter(void);
int *thread_counter(void);
int *thread_ticket(void);
int evaluate(int);
int advance(void);
int add_one(int);
int optional_result(int);
int hidden_count = 1234;
int private_data = 101;
int private_hook(int n) { return n + 202; }

#ifdef OVERRIDE
int shared_count = 12;
_Thread_local int ticket = 5;
int add_one(int n) { return n + 100; }
int optional(int n) { return n * 2; }
enum { TICKET = 5, COUNT = 12, VALUE = 103, OPTIONAL = 6 };
#else
enum { TICKET = 19, COUNT = 11, VALUE = 4, OPTIONAL = -1 };
#endif

static int exercise(void) {
    if (thread_counter() != &total || thread_ticket() != &ticket ||
        (uintptr_t)&total % 64 || total != 23 || ticket != TICKET)
        return 1;
    if (advance() != 123 + TICKET || total != 23 + TICKET)
        return 2;
    ticket = 13;
    return advance() != 236 + TICKET;
}

static void *worker(void *arg) {
    return arg == &total || exercise() ? arg : 0;
}

int main(void) {
    if (counter() != &shared_count || public_counter != &shared_count ||
        shared_count != COUNT || add_one(3) != VALUE || dispatch[0] != add_one ||
        optional_result(3) != OPTIONAL)
        return 1;
    ++shared_count;
    if (evaluate(3) != COUNT + 1 + 31 + 7 + VALUE || hidden_count != 1234)
        return 2;
    if (exercise())
        return 3;
    pthread_t t;
    void *result;
    if (pthread_create(&t, 0, worker, &total) || pthread_join(t, &result) || result)
        return 4;
    return total != 36 + TICKET || ticket != 13;
}
