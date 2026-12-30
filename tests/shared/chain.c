/* A startup dependency chain, executable -> bridge -> origin. The thread
   initializer references an ordinary symbol with a nonzero addend. */
struct Frame { int *p; long n; };

#ifdef ORIGIN
#include <stdlib.h>
int pool[] = { 7, 11, 13, 17 };
_Alignas(128) _Thread_local struct Frame frame = { pool + 2, 31 };
static _Thread_local unsigned sequence;
int *reference(void) { return frame.p; }
long parse_number(const char *s) {
    ++sequence;
    frame.n += strtol(s, 0, 10);
    return frame.n + *frame.p + sequence;
}
extern long parse_alias(const char *) __attribute__((weak, alias("parse_number")));

#elif defined(BRIDGE)
extern int pool[];
extern _Thread_local struct Frame frame;
int *reference(void);
long parse_number(const char *);
long parse_alias(const char *);
static int *const element = pool + 2;

int bridge(int expected) {
    if ((unsigned long)&frame % 128) return 1;
    if (frame.p != pool + 2 || element != frame.p || reference() != element) return 2;
    if (*frame.p != expected || frame.n != 31) return 3;
    if (parse_alias != parse_number || parse_number("-10") != expected + 22) return 4;
    if (parse_alias("8") != expected + 31 || frame.n != 29) return 5;
    return 0;
}

#else
#include <pthread.h>
#ifdef OVERRIDE
int pool[] = { 1, 2, 3, 4 };
enum { EXPECTED = 3 };
#else
enum { EXPECTED = 13 };
#endif
int bridge(int);
static void *worker(void *arg) { return bridge(EXPECTED) ? arg : 0; }
int main(void) {
    pthread_t t;
    void *result;
    int status = bridge(EXPECTED);
    if (status) return status;
    if (pthread_create(&t, 0, worker, &t) || pthread_join(t, &result)) return 6;
    return result != 0;
}
#endif
