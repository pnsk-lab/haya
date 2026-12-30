#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

static int dimension(int *len)
{
    return (*len)++;
}

/* The live arrays are small. Retaining each completed iteration would
   consume tens of MiB, even though all but the outer lifetime have ended. */
static int exercise(int n)
{
    volatile int guard[n];
    guard[0] = 17;
    guard[n - 1] = 23;
    int visits = 0;
    for (int i = 0; i < 8192; ++i) {
        int len = n + (i & 15);
        int j = 0;
        for (volatile int a[dimension(&len)]; j < 3; ++j) {
            CHECK(sizeof a == (len - 1) * sizeof(int));
            if (!j) a[0] = i;
            volatile int b[len];
            b[len - 1] = j;
            switch (j) {
            case 0:
                continue;
            case 1: {
                volatile int c[len];
                c[0] = i;
                CHECK(c[0] == a[0]);
                break;
            }
            default:
                goto finished;
            }
            CHECK(b[len - 1] == 1 && a[0] == i);
            ++visits;
            if (i & 1) break;
        }
    finished:
        CHECK(len == n + (i & 15) + 1);
        CHECK(guard[0] == 17 && guard[n - 1] == 23);
    }
    CHECK(visits == 8192);

    /* A backwards goto leaves the current lifetime and evaluates the
       bound again, including its side effects. */
    int count = 0;
again:
    ++count;
    volatile int row[n + (count & 7)];
    row[n - 1] = count;
    CHECK(row[n - 1] == count && guard[n - 1] == 23);
    if (count < 8192) goto again;
    return 0;
}

int main(void)
{
    return exercise(1024);
}
