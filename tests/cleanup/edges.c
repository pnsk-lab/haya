/* Each asm goto edge leaves a different number of cleanup scopes. */
#define DROP(f) __attribute__((cleanup(f)))
static int trace;

static void note(int *p) { trace = trace * 10 + *p; }

static __attribute__((noinline)) void record(int **p)
{
    /* Exercise the pointed-to VLA before the frame is unwound. */
    volatile int scratch[16];
    scratch[15] = **p;
    trace = trace * 10 + scratch[15];
}

static __attribute__((noinline)) int route(int mode, int n)
{
    trace = 0;
    {
        int outer DROP(note) = 1;
        {
            int array[n];
            int *inner DROP(record) = &array[n - 1];
            *inner = 2;
#ifdef C_EDGES
            if (mode == 0) goto finish;
            if (mode < 0) goto inside;
#else
            asm goto ("testl %0, %0; jz %l[finish]; js %l[inside]"
                      : : "r"(mode) : "cc" : finish, inside);
#endif
            *inner = 3;
        }
inside:
        ++outer;
    }
finish:
    return trace;
}

int main(void)
{
    if (route(0, 50) != 21 || route(-1, 60) != 22 || route(1, 70) != 32)
        return 1;
    return 0;
}
