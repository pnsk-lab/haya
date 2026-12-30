/* The executable supplies the event sink. An optional hook can be absent. */
#include <stdlib.h>
extern void record_plugin_event(int);
extern int plugin_hook(int) __attribute__((weak));

static void first(void) { record_plugin_event(3); }
static void last(void) { record_plugin_event(4); }
__attribute__((constructor)) static void begin(void) {
    record_plugin_event(1);
    if (atexit(first) || atexit(last)) record_plugin_event(9);
}
__attribute__((destructor)) static void finish(void) { record_plugin_event(2); }

#define HIDDEN __attribute__((visibility("hidden")))
HIDDEN int hidden_count = 13;
HIDDEN int hidden_add(int x) { return x + 30; }
int visible_count = 7;
int visible_add(int x) { return x + 10; }
__attribute__((weak)) int weak_add(int x) { return x + 20; }

/* Both symbol-based addresses and local addresses with addends occur in
   this immutable table. The dynamic loader must fix up every element. */
typedef int (*Transform)(int);
static const int marks[] = { 2, 3, 4 };
const struct {
    int *count;
    const int *mark;
    Transform op[4];
} dispatch_table = { &visible_count, marks + 1,
                     { visible_add, weak_add, hidden_add, plugin_hook } };

int query_plugin(int x) {
    const Transform *op = dispatch_table.op;
    if (op[0] != visible_add || op[1] != weak_add || op[2] != hidden_add ||
        op[3] != plugin_hook || dispatch_table.count != &visible_count ||
        dispatch_table.mark != marks + 1)
        return -1;
    if (visible_add(x) != op[0](x) || weak_add(x) != op[1](x) ||
        hidden_add(x) != op[2](x))
        return -2;
    return *dispatch_table.count + *dispatch_table.mark + hidden_count +
           op[0](x) + op[1](x) + op[2](x) + (op[3] ? op[3](x) : 0);
}
