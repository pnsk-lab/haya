#define SECTION(name) __attribute__((section(name)))
#define ALIGN(n) __attribute__((aligned(n)))
typedef int (*Func)(int);

/* The first declaration cannot yet know the natural alignment. */
struct Pending;
extern struct Pending filled, unfilled;
struct Pending { long x; };
char SECTION(".records") lead = 1;
struct Pending SECTION(".records") filled = {7};
struct Pending SECTION(".records") unfilled;

int ordinary = 11;
int SECTION(".slots") prefix = 2;
int SECTION(".slots") pad;
int SECTION(".slots") ALIGN(128) item = 3;
int SECTION(".bss.zero") cleared;
int SECTION(".bss.zero") also_zero = 0;
int SECTION(".data") explicit_data;
const int SECTION(".options") option = 5;
_Thread_local int SECTION(".tdata.counter") counter = 9;
_Thread_local int SECTION(".tbss.cached") cached;
extern int item_name __attribute__((alias("item")));

static int SECTION(".fast") __attribute__((noinline, used)) first(int i) { return i + ordinary; }
static int SECTION(".slow") __attribute__((noinline, used)) slow(int i) { return 2 * i; }

static int SECTION(".fast") ALIGN(64) dispatch(int n) {
    static void *labels[] SECTION(".cases") = { &&compute, &&done };
    goto *labels[n == 12];
compute:
    return first(n) + slow(n) + prefix + pad + item + option + counter + cached;
done:
    return n;
}

extern int api(int) __attribute__((alias("dispatch")));
extern int weak_api(int) __attribute__((weak, alias("api")));
Func SECTION(".ops") entry_point = api;
int *SECTION(".ops") ref = &item;
int *SECTION(".ops") second = &item + 1;

static void setup(void) { explicit_data = 23; }
void (*const run_setup)(void) SECTION(".init_array.01010") = setup;

int main(void) {
    if (item != 3 || option != 5 || counter != 9 || pad || cleared || cached || also_zero)
        return 1;
    if (explicit_data != 23 || item_name != 3 || &item_name != &item || weak_api != api)
        return 2;
    if ((unsigned long)api % 64 || (unsigned long)&item % 128 || ref != &item || second != &item + 1)
        return 3;
    if (((unsigned long)&filled | (unsigned long)&unfilled) % _Alignof(struct Pending))
        return 4;
    pad = 8;
    cached = 100;
    return entry_point(3) != 147 || api(12) != 12;
}
