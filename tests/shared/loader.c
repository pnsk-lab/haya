#include <dlfcn.h>
#include <stdio.h>

static int events;
void record_plugin_event(int code) { events = 10 * events + code; }

/* These names deliberately collide with hidden definitions in the DSO. */
int hidden_count = 999;
int hidden_add(int x) { return x + 900; }

#ifdef OVERRIDE
int visible_count = 70;
int visible_add(int x) { return x + 101; }
int weak_add(int x) { return x + 202; }
int plugin_hook(int x) { return x + 303; }
enum { EXPECTED = 70 + 3 + 13 + 102 + 203 + 31 + 304 };
#else
enum { EXPECTED = 7 + 3 + 13 + 11 + 21 + 31 };
#endif

int main(int argc, char **argv) {
    if (argc != 2) return 1;
    for (int i = 0; i < 2; ++i) {
        events = 0;
        void *lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        if (!lib) {
            fprintf(stderr, "%s\n", dlerror());
            return 2;
        }
        void *again = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
        if (!again || events != 1) return 3;
        int (*query)(int) = (int (*)(int))dlsym(lib, "query_plugin");
        if (!query || !dlsym(lib, "dispatch_table")) return 4;
        if (dlsym(lib, "hidden_count") || dlsym(lib, "hidden_add")) return 5;
        if (query(1) != EXPECTED) return 6;
        if (dlclose(again) || events != 1) return 7;
        /* Registration callbacks must run in reverse order before unload.
           The ELF destructor can run before or after that pair. */
        if (dlclose(lib) || (events != 1243 && events != 1432)) return 8;
    }
    return 0;
}
