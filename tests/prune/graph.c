/* A header-only helper. Its string table, unreachable self-reference,
   external import, TLS, and over-aligned data should all disappear. */
extern int undefined_import;
typedef int (*callback)(void);

static int discard_callback(void) { return undefined_import; }

struct link {
    struct link *next;
    const char *tag;
};

static inline int unused_helper(void) {
    static const char *discard_table[] = {"discard-marker", "shared-name"};
    static struct link discard_cycle = { &discard_cycle, "cycle-marker" };
    static int *discard_ref = &undefined_import;
    static callback discard_functions[] = { discard_callback };
    static _Thread_local int discard_tls = 10;
    static _Thread_local int discard_zero;
    static _Alignas(128) int discard_padding[2048];

    static int discard_used __attribute__((used)) = 55;
    static int explicit_name asm("named_data") = 66;
    static int discard_reserved __attribute__((section(".test.discard"))) = 77;

    return discard_table[1][1] + discard_cycle.tag[0] + *discard_ref + discard_tls +
           discard_zero + discard_padding[1] + discard_used + explicit_name + discard_reserved +
           discard_functions[0]();
}

int exposed = 100;
extern int alternate __attribute__((alias("exposed")));

static const char *const external_root[] = { "shared-name", "secondary" };
/* These allocations finish in the reverse order of their declarations. */
static struct link *file_root = &(struct link){
    .tag = "root",
    .next = &(struct link){ .tag = "nested" }
};

static int leaf(void) { return 9; }
static int branch(void) {
    static callback inner[] = { leaf };
    return inner[0]();
}

static int alias_target(void) { return 11; }
extern int callable_alias(void) __attribute__((alias("alias_target")));

static int jumps(int i) {
    static void *addresses[] = { &&first, &&second };
    goto *addresses[i];
first:
    return 1;
second:
    return 2;
}

#ifdef ASM_ROOTS
static int asm_leaf(void) { return 13; }
#endif

static int work(void) {
    static int marked_used __attribute__((used)) = 55;
    static int reserved __attribute__((section(".test.held"))) = 77;
    static _Alignas(64) int item = 23;
    static _Alignas(64) int zero;
    static _Thread_local int first = 5;
    static _Thread_local int second;
    static struct link live = { &live, "shared-name" };
    static struct link *middle = &live;
    static struct link **chain = &middle;
    static int *pointers[] = { [3] = &alternate, [0] = &item, [2] = &zero };
    static callback outer[] = { branch };

    if (((unsigned long)&item | (unsigned long)&zero) & 63) return 1;
    if ((*chain)->next != &live || (*chain)->tag[7] != 'n') return 2;
    if (pointers[1] || *pointers[3] != 100 || &alternate != &exposed) return 3;
    first++;
    second += first;
    *pointers[2] += *pointers[0];
    if (zero != 23 || second != 6) return 4;
    if (external_root[0][7] != 'n' || external_root[1][1] != 'e') return 5;
    if (outer[0]() != 9 || callable_alias() != 11) return 6;
    if (jumps(0) != 1 || jumps(1) != 2) return 7;
    if (file_root->tag[0] != 'r' || file_root->next->tag[0] != 'n') return 10;

#ifdef ASM_ROOTS
    /* This initializer's only root is an operand printed directly in asm. */
    static const char *only_asm = "operand";
    const char *result;
    asm volatile("movq %c1(%%rip), %0" : "=r"(result) : "i"(&only_asm));
    if (result[2] != 'e') return 8;
    static callback only_asm_ptr = asm_leaf;
    callback f;
    asm volatile("movq %c1(%%rip), %0" : "=r"(f) : "i"(&only_asm_ptr));
    if (f() != 13) return 9;
#endif
    return 0;
}

int main(void) { return work(); }
