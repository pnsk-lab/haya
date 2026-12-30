#define SECTION(name) __attribute__((section(name)))

static int total;
static void add(int n) { total += n; }
static const struct {
    void (*apply)(int);
    int amount;
} steps[] __attribute__((aligned(64))) = {{add, 2}, {add, 3}};

const int zero;
const int SECTION(".data.fixed") fixed = 5;
const int *cursor = &zero;
int *const result = &total;

void SECTION(".boot.text") configure(int amount) { total += amount; }
static void relay(void);
static void __attribute__((noinline)) kept(void) { add(7); }
static void SECTION(".other.text") placed(void) { add(11); }

/* Only this loop has one private call edge from the boot section. */
int SECTION(".boot.data") inputs[] = {1, 2, 3};
static int seen;
static void read_inputs(void) {
    int i = 0;
    while (i < 3)
        seen += inputs[i++];
}
static void shared(void) { seen++; }
static void exposed(void) { seen++; }
static void repeated(void) { seen++; }
static void __attribute__((used)) retained(void) { seen++; }
static void barrier(void) { __asm__ volatile ("" ::: "memory"); }
void (*callback(void))(void) { return exposed; }

/* Calling an ordinary helper from an instrumentation-restricted section
   does not make the restrictions valid inside that helper. */
static int ordinary(void) { return seen + 1; }
int SECTION(".noinstr.text") restricted(void) { return ordinary(); }

void SECTION(".boot.text") setup(void) {
    relay();
    kept();
    placed();
    read_inputs();
    shared();
    exposed();
    repeated();
    repeated();
    retained();
    barrier();
}

/* Exercise a forward declaration and a nested constant expression. */
static void relay(void) { configure(sizeof(steps) / sizeof(steps[0])); }

int main(void) {
    setup();
    shared();
    callback()();
    if (seen != 13 || restricted() != 14)
        return 2;
    cursor = &fixed;
    if (*cursor != 5 || *result != 20 || ((unsigned long)steps & 63))
        return 1;
    for (int i = 0; i < 2; ++i)
        steps[i].apply(steps[i].amount);
    return total != 25;
}
