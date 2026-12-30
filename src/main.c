/* The x86-64 driver keeps each translation unit and its relocations in
   memory, without an assembler, system compiler, linker or temporary file.
   The experimental i386 backend instead uses GNU as for ELF32 objects. */
#include "parse.h"
#include "elf.h"
#include "parallel.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define VERSION "0.1.0"
#define TARGET "x86_64-linux-gnu"

typedef enum { LINK, PARTIAL, OBJECT, ASSEMBLY, CHECK, PREPROCESS, DEPEND } Mode;
typedef enum { SOURCE, BINARY, SHARED, LIBRARY } Kind;

typedef struct {
    const char *path;
    Kind kind;
    bool whole;
} Input;

static Mode mode;
static Link job;
static Vec files, libdirs;
static const char *output, *home;
static bool no_libs, static_link, whole_archive, stats;
static bool deps, user_deps, phony, dump_macros;
static const char *depfile;
static Buf targets;
static size_t tokens;
static int sources, jobs = 1;
static int64_t pp_ns, compile_ns;

static void help(void) {
    puts("Haya C " VERSION " (" TARGET ")\n"
         "Usage: haya [options] file.c [other.c | file.o | lib.a | lib.so ...]\n"
         "       haya [options] -     Read C source from stdin\n"
         "\n"
         "  -o PATH               Output path (executable defaults to a.out)\n"
         "  -j N                  Compile multiple source files in parallel (1..128)\n"
         "  -E                    Preprocess to stdout or -o PATH\n"
         "  -dM                   Dump active macros after preprocessing\n"
         "  -fsyntax-only         Parse and type-check without generating code\n"
         "  -S, -c                Emit assembly or an ELF object per source\n"
         "  -m16, -m32            Experimental freestanding i386 (-c, -S, -E, syntax)\n"
         "  -march=i386, -march=i686  Select the 32-bit x86 instruction baseline\n"
         "  -mregparm=N           Pass 0 to 3 i386 integer words in registers\n"
         "  -msoft-float          i386 integer-only target (no floating-point ABI)\n"
         "  -fpic, -fPIC          Position-independent code, including ELF32 -m32\n"
         "  -fvisibility=NAME     default, hidden, protected or internal\n"
         "  -ftls-model=MODEL     x86-64 local-exec or initial-exec\n"
         "  -r                    Merge inputs into a relocatable ELF object\n"
         "  -std=MODE             c99, c11, c17 or corresponding gnu modes (gnu17)\n"
         "  -O0, -O, -O1..3       Disable or enable local optimization (on by default)\n"
         "  -foptimize-sibling-calls  Optimize direct scalar forwarding and tail recursion\n"
         "  -g, -g0               Enable or disable DWARF source lines and functions\n"
         "  -mno-red-zone         Avoid the SysV red zone for leaf functions\n"
         "  -mpreferred-stack-boundary=3  Use 8-byte x86 stacks (nonstandard ABI)\n"
         "  -mindirect-branch=    keep, thunk-extern or thunk-inline\n"
         "  -mfunction-return=    keep or thunk-extern (x86-64)\n"
         "  -I DIR, -isystem DIR  Add user or system header search path\n"
         "  -include FILE         Include before each source file\n"
         "  -D NAME[=VALUE]       Define a macro (-U NAME undefines one)\n"
         "  -M, -MM               Print Make dependencies, all or user headers only\n"
         "  -MD, -MMD             Also write dependencies while compiling\n"
         "  -MF FILE, -MT TARGET  Set dependency output and Make target\n"
         "  -Wall, -Werror, -w    Enable, promote, or suppress warnings\n"
         "  -W[no-]pointer-sign   Warn on pointer target signedness changes (default on)\n"
         "  -L DIR, -l NAME       Add library search path or link library\n"
         "  -pie, -no-pie         Link a dynamic PIE or fixed-address ELF (default)\n"
         "  -shared               Link an ELF shared library from PIC inputs\n"
         "  -Wl,-soname,NAME      Set the shared library's DT_SONAME\n"
         "  -Wl,-z,defs           Reject unresolved strong imports in a library\n"
         "  -static               Use Haya's built-in Linux runtime without a loader\n"
         "  -static -lm           Also link the built-in real and complex math library\n"
         "  -nostdinc, -nostdlib  Omit bundled headers or startup and default libs\n"
         "  -e SYMBOL, -s         Set entry point or strip the executable\n"
         "  --print-resource-dir  Show active resource root (HAYA_HOME overrides)\n"
         "  --stats, --version    Report timings or show compiler version");
}

static bool eq(const char *s, const char *t) {
    return strcmp(s, t) == 0;
}

static bool starts(const char *s, const char *prefix) {
    return !strncmp(s, prefix, strlen(prefix));
}

static const char *basename_of(const char *path) {
    const char *slash = strrchr(path, '/');
    return slash ? slash + 1 : path;
}

static char *extension(const char *path, const char *suffix, bool keep_dir) {
    if (eq(path, "-")) path = "stdin";
    const char *name = basename_of(path);
    const char *start = keep_dir ? path : name;
    const char *end = strrchr(name, '.');
    if (!end || end == name) end = name + strlen(name);
    return format("%.*s%s", (int)(end - start), start, suffix);
}

static bool exists(const char *path) {
    if (starts(path, "@haya/")) return bundled(path, NULL);
    return !access(path, R_OK);
}

static const char *directory(const char *path) {
    const char *slash = strrchr(path, '/');
    if (!slash) return ".";
    return slash == path ? "/" : copystr(path, (size_t)(slash - path));
}

/* Locate a relocatable tree both in a checkout and under PREFIX/lib/haya.
   A compiler launched via PATH or through a symlink finds the same headers. */
static const char *resources(const char *argv0) {
    const char *env = getenv("HAYA_HOME");
    if (env && *env) return env;
    if (bundled("@haya/include/__haya_types.h", NULL)) return "@haya";
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf));
    const char *exe = n > 0 && (size_t)n < sizeof(buf) ? copystr(buf, (size_t)n) : argv0;
    const char *dir = directory(exe);
    const char *parent = directory(dir);
    const char *roots[] = { dir, parent, format("%s/lib/haya", parent), directory(parent) };
    for (size_t i = 0; i < COUNT(roots); i++) {
        if (exists(format("%s/include/__haya_types.h", roots[i]))) return roots[i];
    }
    return dir;
}

static int64_t now(void) {
    if (!stats) return 0;
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) return 0;
    return t.tv_sec * 1000000000L + t.tv_nsec;
}

static const char *argument(char **argv, int *i, int prefix) {
    const char *a = argv[*i];
    if (prefix && a[prefix]) return a + prefix;
    const char *v = argv[++*i];
    if (!v || !*v) fatal("missing argument to '%s'", a);
    return v;
}

static bool is_shared(const char *name) {
    const char *p = basename_of(name);
    while ((p = strstr(p, ".so"))) {
        p += 3;
        if (!*p || (*p == '.' && p[1] >= '0' && p[1] <= '9')) return true;
    }
    return false;
}

static Kind input_kind(const char *name) {
    const char *ext = strrchr(basename_of(name), '.');
    if (ext && (eq(ext, ".o") || eq(ext, ".a") || eq(ext, ".obj"))) return BINARY;
    if (is_shared(name)) return SHARED;
    if (eq(name, "-") || (ext && (eq(ext, ".c") || eq(ext, ".h") || eq(ext, ".i"))))
        return SOURCE;

    /* A file produced by -c -o need not have a conventional suffix.
       Never consume the prefix of a pipe while probing for ELF or ar. */
    struct stat st;
    if (!stat(name, &st) && S_ISREG(st.st_mode)) {
        int fd = open(name, O_RDONLY);
        if (fd >= 0) {
            char magic[8];
            ssize_t n = read(fd, magic, sizeof(magic));
            close(fd);
            if ((n >= SELFMAG && !memcmp(magic, ELFMAG, SELFMAG)) ||
                (n == 8 && !memcmp(magic, "!<arch>\n", 8))) return BINARY;
        }
    }
    return SOURCE;
}

/* Guard literal paths and links to the same inode. Index each path at
   most once across a batch of translation units. No input stat is needed
   until an output already exists. */
static Map names, identities;
static Vec paths;
static int indexed;

static void remember(const char *path) {
    if (!eq(path, "-") && !starts(path, "@haya/") && !map_get(&names, path)) {
        /* The caller may release this translation unit before we write
           the final image. Keep a session-owned spelling for inode checks. */
        char *saved = copystr(path, strlen(path));
        map_set(&names, saved, saved);
        push(&paths, saved);
    }
}

static void protect_output(const char *path) {
    if (eq(path, "-")) return;
    struct stat st;
    bool present = !stat(path, &st);
    if (present && S_ISCHR(st.st_mode)) return;
    if (map_get(&names, path)) fatal("output '%s' would overwrite an input or another output", path);
    if (present) {
        while (indexed < paths.len) {
            const char *name = paths.data[indexed++];
            struct stat other;
            if (stat(name, &other)) continue;
            uint64_t key[2] = { other.st_dev, other.st_ino };
            map_setn(&identities, copystr((const char *)key, sizeof(key)), sizeof(key), (void *)name);
        }
        uint64_t key[2] = { st.st_dev, st.st_ino };
        const char *alias = map_getn(&identities, (const char *)key, sizeof(key));
        if (alias) fatal("output '%s' would overwrite '%s'", path, alias);
    }
    remember(path);
}

static void input(const char *name, Kind kind) {
    Input *f = NEW(Input);
    f->path = name;
    f->kind = kind;
    f->whole = whole_archive;
    if (kind == SOURCE) sources++;
    if (kind != LIBRARY) remember(name);
    push(&files, f);
}

/* Make needs a doubled dollar sign and extra backslashes before a space. */
static void make_word(Buf *b, const char *s) {
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '$') byte(b, '$');
        else if (s[i] == '#') byte(b, '\\');
        else if (s[i] == ' ' || s[i] == '\t') {
            for (size_t j = i; j && s[j - 1] == '\\'; j--) byte(b, '\\');
            byte(b, '\\');
        }
        byte(b, (unsigned char)s[i]);
    }
}

static void link_policy(const char *value) {
    if (eq(value, "defs")) job.no_undefined = true;
    else if (eq(value, "undefs")) job.no_undefined = false;
    else if (!eq(value, "now") && !eq(value, "relro") && !eq(value, "text") &&
             !eq(value, "noexecstack"))
        fatal("unsupported linker option '-z %s'", value);
}

static void link_options(const char *list) {
    Vec args = {0};
    for (;;) {
        const char *end = strchr(list, ',');
        push(&args, end ? copystr(list, (size_t)(end - list)) : (char *)list);
        if (!end) break;
        list = end + 1;
    }
    for (int i = 0; i < args.len; i++) {
        const char *a = args.data[i];
        if (eq(a, "--whole-archive")) whole_archive = true;
        else if (eq(a, "--no-whole-archive")) whole_archive = false;
        /* The linker treats every diagnostic as fatal already. Do not
           promote unrelated front-end warnings on a compile+link. */
        else if (eq(a, "--fatal-warnings")) continue;
        else if (eq(a, "-s") || eq(a, "--strip-all")) job.strip = true;
        else if (eq(a, "-pie") || eq(a, "--pie")) job.pie = true;
        else if (eq(a, "-no-pie") || eq(a, "--no-pie")) job.pie = false;
        else if (eq(a, "-shared") || eq(a, "--shared")) job.shared = true;
        else if (eq(a, "--no-undefined")) job.no_undefined = true;
        else if (eq(a, "-Bsymbolic")) job.symbolic = true;
        else if (eq(a, "-Bsymbolic-functions")) job.symbolic_functions = true;
        else if (eq(a, "-E") || eq(a, "--export-dynamic")) job.export_dynamic = true;
        else if (eq(a, "-rpath") || eq(a, "--rpath") || starts(a, "-rpath=") ||
                 starts(a, "--rpath=") || eq(a, "-e") || eq(a, "--entry") ||
                 eq(a, "--dynamic-linker") || eq(a, "-z") ||
                 eq(a, "-soname") || eq(a, "--soname") || eq(a, "-h") ||
                 starts(a, "-soname=") || starts(a, "--soname=")) {
            const char *v = strchr(a, '=');
            if (v) v++;
            else if (++i < args.len) v = args.data[i];
            if (!v || !*v) fatal("missing argument to linker option '%s'", a);
            if (eq(a, "--dynamic-linker")) job.interp = v;
            else if (eq(a, "-z")) link_policy(v);
            else if (eq(a, "-h") || starts(a, "-soname") || starts(a, "--soname"))
                job.soname = v;
            else if (eq(a, "-e") || eq(a, "--entry")) job.entry = v;
            else job.runpath = job.runpath ? format("%s:%s", job.runpath, v) : v;
        } else fatal("unsupported linker option '%s'", a);
    }
}

static void standard(const char *s) {
    static const struct {
        const char *name;
        const char *canonical;
    } modes[] = {
        { "c99", "c99" }, { "c9x", "c99" }, { "iso9899:1999", "c99" }, { "iso9899:199x", "c99" },
        { "c11", "c11" }, { "c1x", "c11" }, { "iso9899:2011", "c11" },
        { "c17", "c17" }, { "iso9899:2017", "c17" },
        { "c18", "c18" }, { "iso9899:2018", "c18" },
        { "gnu99", "gnu99" }, { "gnu9x", "gnu99" },
        { "gnu11", "gnu11" }, { "gnu1x", "gnu11" },
        { "gnu17", "gnu17" }, { "gnu18", "gnu18" },
    };
    for (size_t i = 0; i < COUNT(modes); i++) {
        if (eq(s, modes[i].name)) {
            opt.std = modes[i].canonical;
            return;
        }
    }
    fatal("unsupported C standard '%s'", s);
}

/* A request to stop earlier in the pipeline takes priority over a later
   stage regardless of option order, as in -c -fsyntax-only. */
static void stop_after(Mode stage) {
    if (mode < stage) mode = stage;
}

static void arguments(int argc, char **argv) {
    opt.std = "gnu17";
    opt.x86_bits = 64;
    opt.x86_arch = 386;
    opt.optimize = true;
    bool end = false, force_c = false, stdin_used = false;
    bool i386_option = false, hosted = false, pic = false;
    for (int i = 1; i < argc; i++) {
        char *a = argv[i];
        if (end || a[0] != '-' || !a[1]) {
            if (eq(a, "-")) {
                if (stdin_used) fatal("stdin specified more than once");
                stdin_used = true;
            }
            input(a, force_c ? SOURCE : input_kind(a));
        } else if (eq(a, "--")) end = true;
        else if (eq(a, "--help") || eq(a, "-h")) { help(); exit(0); }
        else if (eq(a, "--version") || eq(a, "-dumpmachine") || eq(a, "-dumpversion") ||
                 eq(a, "--print-resource-dir")) {
            puts(eq(a, "--version") ? "Haya C " VERSION " (" TARGET ")" :
                 eq(a, "-dumpmachine") ? TARGET : eq(a, "-dumpversion") ? VERSION : resources(argv[0]));
            exit(0);
        } else if (eq(a, "--stats")) stats = true;
        else if (starts(a, "-j")) {
            const char *n = argument(argv, &i, 2);
            jobs = 0;
            for (; *n; n++) {
                if (*n < '0' || *n > '9' || jobs * 10 + (*n - '0') > MAX_JOBS)
                    fatal("-j expects an integer from 1 to %d", MAX_JOBS);
                jobs = jobs * 10 + (*n - '0');
            }
            if (!jobs) fatal("-j expects an integer from 1 to %d", MAX_JOBS);
        } else if (eq(a, "-dM")) {
            dump_macros = true;
            stop_after(PREPROCESS);
        } else if (eq(a, "-E")) stop_after(PREPROCESS);
        else if (eq(a, "-fsyntax-only")) stop_after(CHECK);
        else if (eq(a, "-c")) stop_after(OBJECT);
        else if (eq(a, "-S")) stop_after(ASSEMBLY);
        else if (eq(a, "-r")) stop_after(PARTIAL);
        else if (starts(a, "-o")) output = argument(argv, &i, 2);
        else if (starts(a, "-x")) {
            const char *v = argument(argv, &i, 2);
            opt.asm_input = eq(v, "assembler-with-cpp");
            if (!opt.asm_input && !eq(v, "c") && !eq(v, "none"))
                fatal("unsupported input language '%s'", v);
            force_c = opt.asm_input || eq(v, "c");
        } else if (starts(a, "-std=")) standard(a + 5);
        else if (eq(a, "-g") || eq(a, "-g1") || eq(a, "-gline-tables-only")) opt.debug = true;
        else if (eq(a, "-g0")) opt.debug = false;
        else if (eq(a, "-O0")) opt.optimize = false;
        else if (eq(a, "-O") || eq(a, "-O1") || eq(a, "-O2") || eq(a, "-O3") ||
                 eq(a, "-Os") || eq(a, "-Og")) opt.optimize = true;
        else if (eq(a, "-Werror")) opt.werror = true;
        else if (eq(a, "-Wno-error")) opt.werror = false;
        else if (eq(a, "-Wpointer-sign")) opt.no_pointer_sign = false;
        else if (eq(a, "-Wno-pointer-sign")) opt.no_pointer_sign = true;
        else if (eq(a, "-Wno-frame-larger-than")) opt.frame_limit = 0;
        else if (starts(a, "-Wframe-larger-than=")) {
            const char *v = a + sizeof("-Wframe-larger-than=") - 1;
            if (!*v)
                fatal("missing frame size limit");
            unsigned limit = 0;
            for (; *v; v++) {
                unsigned digit = *v - '0';
                if (digit > 9 || limit > (INT_MAX - digit) / 10)
                    fatal("invalid frame size limit '%s'", a);
                limit = limit * 10 + digit;
            }
            opt.frame_limit = limit + 1;
        }
        else if (eq(a, "-w")) opt.quiet = true;
        else if (eq(a, "-Wall") || eq(a, "-Wextra")) opt.quiet = false;
        else if (eq(a, "-fsigned-char") || eq(a, "-fno-unsigned-char")) opt.unsigned_char = false;
        else if (eq(a, "-funsigned-char") || eq(a, "-fno-signed-char")) opt.unsigned_char = true;
        else if (eq(a, "-fshort-wchar")) opt.short_wchar = true;
        else if (eq(a, "-fno-short-wchar")) opt.short_wchar = false;
        else if (starts(a, "-ftls-model=")) {
            const char *name = a + sizeof("-ftls-model=") - 1;
            opt.tls_model = tls_model_named(name);
            if (!opt.tls_model)
                fatal("unsupported TLS model '%s'", name);
        } else if (eq(a, "-mcmodel=kernel")) opt.kernel = true;
        else if (eq(a, "-mindirect-branch=keep")) opt.indirect_branch = THUNK_KEEP;
        else if (eq(a, "-mindirect-branch=thunk-extern")) opt.indirect_branch = THUNK_EXTERN;
        else if (eq(a, "-mindirect-branch=thunk-inline")) opt.indirect_branch = THUNK_INLINE;
        else if (eq(a, "-mfunction-return=keep")) opt.function_return = THUNK_KEEP;
        else if (eq(a, "-mfunction-return=thunk-extern")) opt.function_return = THUNK_EXTERN;
        else if (eq(a, "-mindirect-branch-register")) opt.indirect_register = true;
        else if (eq(a, "-mno-indirect-branch-register")) opt.indirect_register = false;
        else if (eq(a, "-mindirect-branch-cs-prefix")) opt.indirect_cs = true;
        else if (eq(a, "-mno-indirect-branch-cs-prefix")) opt.indirect_cs = false;
        else if (eq(a, "-ffunction-sections")) opt.function_sections = true;
        else if (eq(a, "-fno-function-sections")) opt.function_sections = false;
        else if (eq(a, "-fdata-sections")) opt.data_sections = true;
        else if (eq(a, "-fno-data-sections")) opt.data_sections = false;
        else if (eq(a, "-m16")) opt.x86_bits = 16;
        else if (eq(a, "-m32")) opt.x86_bits = 32;
        else if (eq(a, "-m64")) opt.x86_bits = 64;
        else if (eq(a, "-march=i386")) {
            i386_option = true;
            opt.x86_arch = 386;
        } else if (eq(a, "-march=i686")) {
            i386_option = true;
            opt.x86_arch = 686;
        }
        else if (eq(a, "-msoft-float")) {
            i386_option = true;
            opt.no_simd = true;
            push(&opt.defines, "D_SOFT_FLOAT=1");
        } else if (eq(a, "-falign-functions=1") || eq(a, "-falign-functions=4") ||
                   eq(a, "-falign-functions=8") || eq(a, "-falign-functions=16")) {
            i386_option = true;
            opt.i386_align = atoi(a + sizeof("-falign-functions=") - 1);
        }
        else if (eq(a, "-mpreferred-stack-boundary=2") ||
                 eq(a, "-mpreferred-stack-boundary=3") ||
                 eq(a, "-mpreferred-stack-boundary=4")) {
            opt.stack4 = eq(a, "-mpreferred-stack-boundary=2");
            opt.stack8 = eq(a, "-mpreferred-stack-boundary=3");
        } else if (eq(a, "-mincoming-stack-boundary=2")) opt.stack4 = true;
        else if (starts(a, "-mregparm=")) {
            if (a[10] < '0' || a[10] > '3' || a[11])
                fatal("-mregparm expects 0 to 3");
            i386_option = true;
            opt.regparm = a[10] - '0';
        } else if (eq(a, "-fasynchronous-unwind-tables") || eq(a, "-funwind-tables"))
            opt.unwind = true;
        else if (eq(a, "-fno-asynchronous-unwind-tables") || eq(a, "-fno-unwind-tables"))
            opt.unwind = false;
        else if (eq(a, "-mcmodel=small")) opt.kernel = false;
        else if (starts(a, "-fvisibility=")) {
            const char *v = a + sizeof("-fvisibility=") - 1;
            opt.visibility = visibility_named(v);
            if (opt.visibility == VIS_INVALID)
                fatal("unknown visibility '%s'", v);
        }
        else if (eq(a, "-fno-omit-frame-pointer")) opt.frame_pointer = true;
        else if (eq(a, "-fomit-frame-pointer")) opt.frame_pointer = false;
        else if (eq(a, "-foptimize-sibling-calls")) opt.sibling_calls = true;
        else if (eq(a, "-fno-optimize-sibling-calls")) opt.sibling_calls = false;
        else if (eq(a, "-mskip-rax-setup")) opt.skip_rax = true;
        else if (eq(a, "-mno-skip-rax-setup")) opt.skip_rax = false;
        else if (eq(a, "-mno-fp-ret-in-387")) opt.no_x87_ret = true;
        else if (eq(a, "-mfp-ret-in-387")) opt.no_x87_ret = false;
        else if (eq(a, "-mno-80387") || eq(a, "-mno-sse") || eq(a, "-mno-sse2") || eq(a, "-mgeneral-regs-only"))
            opt.no_simd = true;
        else if (eq(a, "-mno-red-zone")) opt.no_red_zone = true;
        else if (eq(a, "-mred-zone")) opt.no_red_zone = false;
        else if (eq(a, "-ffreestanding") || eq(a, "-fhosted")) {
            hosted = eq(a, "-fhosted");
            opt.freestanding = !hosted;
        }
        else if (eq(a, "-nostdinc")) opt.no_stdinc = true;
        else if (starts(a, "-I")) push(&opt.includes, (char *)argument(argv, &i, 2));
        else if (starts(a, "-isystem")) push(&opt.sysincludes, (char *)argument(argv, &i, 8));
        else if (starts(a, "-include")) push(&opt.forced, (char *)argument(argv, &i, 8));
        else if (starts(a, "-D") || starts(a, "-U")) {
            const char *v = argument(argv, &i, 2);
            push(&opt.defines, format("%c%s", a[1], v));
        } else if (eq(a, "-M") || eq(a, "-MM") || eq(a, "-MD") || eq(a, "-MMD")) {
            deps = true;
            user_deps = a[2] == 'M';
            if (!strchr(a, 'D')) stop_after(DEPEND);
        } else if (starts(a, "-MF")) depfile = argument(argv, &i, 3);
        else if (eq(a, "-MP")) phony = true;
        else if (starts(a, "-MT") || starts(a, "-MQ")) {
            const char *v = argument(argv, &i, 3);
            if (targets.len) byte(&targets, ' ');
            if (a[2] == 'Q') make_word(&targets, v);
            else append(&targets, v, strlen(v));
        } else if (eq(a, "-nostdlib")) job.nostart = no_libs = true;
        else if (eq(a, "-nodefaultlibs")) no_libs = true;
        else if (eq(a, "-nostartfiles")) job.nostart = true;
        else if (eq(a, "-static")) static_link = true;
        else if (eq(a, "-shared")) job.shared = true;
        else if (eq(a, "-z")) link_policy(argument(argv, &i, 0));
        else if (eq(a, "-pie")) job.pie = true;
        else if (eq(a, "-no-pie")) job.pie = false;
        else if (eq(a, "-s")) job.strip = true;
        else if (eq(a, "-rdynamic")) job.export_dynamic = true;
        else if (eq(a, "-pthread")) push(&opt.defines, "D_REENTRANT=1");
        else if (starts(a, "-L")) push(&libdirs, (char *)argument(argv, &i, 2));
        else if (starts(a, "-l")) input(argument(argv, &i, 2), LIBRARY);
        else if (starts(a, "-Wl,")) link_options(a + 4);
        else if (eq(a, "-e")) job.entry = argument(argv, &i, 0);
        else if (eq(a, "-fPIC") || eq(a, "-fpic") || eq(a, "-fPIE") || eq(a, "-fpie") ||
                 eq(a, "-fno-pie") || eq(a, "-fno-pic") ||
                 eq(a, "-fno-PIE") || eq(a, "-fno-PIC")) {
            if (pic) {
                push(&opt.defines, "U__PIC__");
                push(&opt.defines, "U__pic__");
                push(&opt.defines, "U__PIE__");
                push(&opt.defines, "U__pie__");
            }
            pic = a[2] != 'n';
            opt.pic = pic && (a[4] == 'c' || a[4] == 'C');
            if (pic) {
                int level = a[2] == 'P' ? 2 : 1;
                push(&opt.defines, format("D__PIC__=%d", level));
                push(&opt.defines, format("D__pic__=%d", level));
                if (!opt.pic) {
                    push(&opt.defines, format("D__PIE__=%d", level));
                    push(&opt.defines, format("D__pie__=%d", level));
                }
            }
        } else if (eq(a, "-P") || eq(a, "-pipe") || eq(a, "-fno-common") ||
                   eq(a, "-fno-strict-aliasing") || eq(a, "-fno-jump-tables") ||
                   eq(a, "-fno-stack-protector") || eq(a, "-fno-gcse") ||
                   eq(a, "-fno-builtin") || eq(a, "-fno-builtin-wcslen") ||
                   eq(a, "-march=x86-64") ||
                   eq(a, "-mno-avx") || eq(a, "-mno-sse4a") ||
                   eq(a, "-mno-mmx") || eq(a, "-mno-3dnow")) {
            /* These are already the default settings. */
        } else fatal("unrecognized option '%s' (see --help)", a);
    }

    if (!files.len) fatal("no input files (see --help)");
    if (mode >= OBJECT && !sources) fatal("no C input files");
    if (mode >= OBJECT && output && sources > 1 && mode != DEPEND &&
        !(mode == PREPROCESS && eq(output, "-")))
        fatal("cannot use a single -o with multiple sources in this mode");
    if (!deps && (targets.len || depfile || phony))
        fatal("dependency options require -M, -MM, -MD or -MMD");
    if (opt.asm_input && mode < PREPROCESS)
        fatal("-x assembler-with-cpp requires -E, -M or -MM");
    opt.syntax_only = mode == CHECK;
    opt.assembly = mode == ASSEMBLY || (ilp32() && mode == OBJECT);
    if (ilp32() || opt.kernel) opt.pic = false;
    if (ilp32() && opt.tls_model)
        fatal("-ftls-model requires -m64");
    if (!opt.tls_model)
        opt.tls_model = opt.pic ? TLS_INITIAL_EXEC : TLS_LOCAL_EXEC;
    if (mode != ASSEMBLY && mode != OBJECT)
        opt.function_sections = opt.data_sections = false;
    if (ilp32()) {
        if (opt.stack8 && opt.x86_bits == 16)
            fatal("-mpreferred-stack-boundary=3 requires -m32 or -m64");
        if (mode < OBJECT)
            fatal("-m%d supports only -c, -S, -E, -fsyntax-only and dependency output", opt.x86_bits);
        if (opt.kernel)
            fatal("-mcmodel=kernel requires -m64");
        if (opt.indirect_branch == THUNK_EXTERN || opt.function_return == THUNK_EXTERN)
            fatal("external x86 thunks require -m64");
        if (opt.x86_bits == 16 && opt.indirect_branch == THUNK_INLINE)
            fatal("inline x86 thunks require -m32 or -m64");
        if (hosted)
            fatal("-m%d is freestanding only", opt.x86_bits);
        if (opt.assembly && (opt.debug || opt.unwind))
            fatal("i386 assembly/object emission does not support -g or unwind tables");
        if (opt.assembly && opt.x86_bits == 16 && pic)
            fatal("-m16 assembly/object emission does not support PIC");
        opt.i386_pic = pic;
        opt.freestanding = true;
        init_ilp32_types();
    } else if (i386_option || opt.stack4) {
        fatal("i386 options require -m16 or -m32");
    }
    if (opt.unwind && mode != ASSEMBLY && !opt.syntax_only && mode != PREPROCESS)
        fatal("-fasynchronous-unwind-tables requires -S");
    ty_char->is_unsigned = opt.unsigned_char;
    job.relocatable = mode == PARTIAL;
    if (job.shared && mode <= PARTIAL) {
        if (job.pie || job.relocatable || static_link || opt.kernel || job.interp)
            fatal("cannot combine -shared with %s", job.pie ? "-pie" :
                  job.relocatable ? "-r" : static_link ? "-static" :
                  opt.kernel ? "-mcmodel=kernel" : "--dynamic-linker");
        job.nostart = true;
        opt.relro = true;
    } else if (job.soname && mode <= PARTIAL) {
        fatal("-soname requires -shared");
    }
    if (job.pie && job.relocatable)
        fatal("cannot combine -pie and -r");
    if (job.pie && mode == LINK && (static_link || opt.kernel))
        fatal("cannot combine -pie and %s", static_link ? "-static" : "-mcmodel=kernel");
    if (!output && mode <= PARTIAL) output = "a.out";
    if (mode != DEPEND && output && depfile && eq(output, depfile))
        fatal("dependency output conflicts with '%s'", output);
    if (sources && !opt.no_stdinc) {
        home = resources(argv[0]);
        push(&opt.sysincludes, format("%s/include", home));
    }
    if (static_link && !home) home = resources(argv[0]);
}

static bool system_header(const char *path) {
    for (int i = 0; i < opt.sysincludes.len; i++) {
        const char *dir = opt.sysincludes.data[i];
        size_t n = strlen(dir);
        while (n && dir[n - 1] == '/') n--;
        if (!strncmp(path, dir, n) && path[n] == '/') return true;
    }
    return false;
}

static void dependencies(Buf *out, const char *target) {
    if (targets.len) append(out, targets.data, targets.len);
    else make_word(out, target);
    byte(out, ':');
    for (int pass = 0; pass <= (int)phony; pass++) {
        for (int i = pass; i < opt.deps.len; i++) {
            const char *path = opt.deps.data[i];
            /* Only filesystem prerequisites can be resolved by Make. */
            if (bundled(path, NULL) || (!i && eq(path, "<stdin>"))) continue;
            if (i && user_deps && system_header(path)) continue;
            if (!pass) byte(out, ' ');
            make_word(out, path);
            if (pass) append(out, ":\n", 2);
        }
        if (!pass) byte(out, '\n');
    }
}

static const char *find_library(const char *name) {
    static const char *system_dirs[] = {
        "/lib/x86_64-linux-gnu", "/usr/lib/x86_64-linux-gnu",
        "/usr/local/lib", "/lib64", "/usr/lib64", "/lib", "/usr/lib"
    };
    bool archive = static_link || job.relocatable;
    for (int i = 0; i < libdirs.len + (int)COUNT(system_dirs); i++) {
        bool system = i >= libdirs.len;
        /* Prefer an explicit -L override, then the bundled runtime.
           A system libm.a may require glibc internals and TLS. */
        if (system && static_link && eq(name, "m"))
            return NULL; /* bundled -lm */
        const char *dir = system ? system_dirs[i - libdirs.len] : libdirs.data[i];
        if (name[0] == ':') {
            const char *path = format("%s/%s", dir, name + 1);
            if (exists(path)) return path;
            continue;
        }
        if (!archive) {
            /* Development linker scripts need not be installed on the host. */
            if (system && (eq(name, "c") || eq(name, "m"))) {
                const char *soname = format("%s/lib%s.so.6", dir, name);
                if (exists(soname)) return soname;
            }
            const char *so = format("%s/lib%s.so", dir, name);
            if (exists(so)) return so;
        }
        const char *ar = format("%s/lib%s.a", dir, name);
        if (exists(ar)) return ar;
    }
    fatal("cannot find library -l%s", name);
}

static void shared(const char *path) {
    if (static_link || job.relocatable)
        fatal("cannot use shared object '%s' in %s mode", path, static_link ? "-static" : "-r");
    Library *lib = read_shared(path);
    for (int i = 0; i < job.libs.len; i++) {
        Library *old = job.libs.data[i];
        if (eq(old->name, lib->name)) {
            close_shared(lib);
            return;
        }
    }
    remember(lib->path);
    push(&job.libs, lib);
}

static void binary_input(const char *path, bool whole) {
    remember(path);
    if (is_shared(path)) {
        shared(path);
        return;
    }
    size_t n;
    unsigned char *data = read_file(path, &n);
    if (!data) fatal("%s: %s", path, strerror(errno));
    if (n >= 8 && !memcmp(data, "!<arch>\n", 8)) {
        add_archive(&job, path, data, n, whole);
    } else if (n >= sizeof(Elf64_Ehdr) && !memcmp(data, ELFMAG, SELFMAG) &&
               ((Elf64_Ehdr *)data)->e_type == ET_DYN) {
        shared(path);
    } else {
        push(&job.inputs, read_obj(path, data, n));
    }
}

static Object *builtins[2];

static void runtime(bool math) {
    if (builtins[math]) return;
    const char *path = format("%s/lib/%s.o", home, math ? "hayam" : "haya");
    size_t n;
    unsigned char *data = read_file(path, &n);
    if (!data)
        fatal("missing static runtime '%s' (build it or set HAYA_HOME)", path);
    remember(path);
    builtins[math] = read_obj(path, data, n);
    push(&job.inputs, builtins[math]);
}

static Buf common_deps;

typedef struct {
    Object *obj;
    Vec deps;
    Buf output, messages;
    size_t tokens, peak;
    int64_t pp_ns, compile_ns;
} Result;

static void translate(const char *path, Result *r) {
    int64_t t = now();
    int count;
    unit_arena(sources > 1);
    if (dump_macros) opt.macro_dump = &r->output;
    Token *stream = preprocess(path, &count);
    opt.macro_dump = NULL;
    r->tokens = count;
    int64_t p = now();
    r->pp_ns = p - t;
    if (mode < PREPROCESS) {
        r->obj = new_object(path);
        parse(r->obj, stream);
    }
    if (mode == PREPROCESS && !dump_macros) print_tokens(&r->output, stream);
    r->compile_ns = now() - p;
    r->deps = opt.deps;
    r->peak = arena_bytes();
    unit_arena(false);
}

static const char *find_assembler(void) {
    const char *path = getenv("PATH");
    if (!path)
        path = "/usr/bin:/bin";
    for (const char *p = path;;) {
        const char *colon = strchr(p, ':');
        size_t n = colon ? (size_t)(colon - p) : strlen(p);
        const char *dir = n ? copystr(p, n) : ".";
        const char *as = format("%s/as", dir);
        if (!access(as, X_OK))
            return as;
        if (!colon)
            return NULL;
        p = colon + 1;
    }
}

static bool assemble32(const char *as, const char *input, const char *output) {
    char *const args[] = { "as", "--32", (char *)input, "-o", (char *)output, NULL };
    pid_t pid = fork();
    if (pid < 0)
        fatal("cannot start GNU assembler: %s", strerror(errno));
    if (!pid) {
        execv(as, args);
        _exit(127);
    }
    int status;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR)
            fatal("cannot wait for GNU assembler: %s", strerror(errno));
    }
    return WIFEXITED(status) && !WEXITSTATUS(status);
}

/* The i386 backend emits GNU assembly. Keep that explicit assembler dependency
   inside the driver so -c still produces the ELF32 object expected by ar/ld. */
static void write_i386_obj(Object *obj, const char *path) {
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp)
        tmp = "/tmp";
    char *dir = format("%s/haya-i386-XXXXXX", tmp);
    if (!mkdtemp(dir))
        fatal("cannot create temporary directory in '%s': %s", tmp, strerror(errno));
    const char *input = format("%s/input.s", dir);
    const char *object = format("%s/output.o", dir);
    write_asm(obj, input);
    const char *as = find_assembler();
    if (!as)
        fatal("cannot find GNU assembler 'as' in PATH (required for i386 object output)");
    bool ok = assemble32(as, input, object);
    size_t size = 0;
    unsigned char *data = ok ? read_file(object, &size) : NULL;
    if (data)
        write_file(path, data, size, false);
    unlink(input);
    unlink(object);
    rmdir(dir);
    if (!ok)
        fatal("GNU assembler failed while creating '%s'", path);
    if (!data)
        fatal("GNU assembler did not create '%s'", object);
}

/* Keep only the information needed by the writer and linker. Publication
   uses the parent session or, after fork, the inherited shared mapping. */
static Result *save_unit(const char *path, bool shared) {
    Result temp = {0};
    opt.messages = &temp.messages;
    translate(path, &temp);
    opt.messages = NULL;
    if (shared) result_arena(NULL, 0);
    Result *r = NEW(Result);
    if (mode < CHECK) r->obj = retain_object(temp.obj);
    for (int i = 0; i < temp.deps.len; i++) {
        const char *dep = temp.deps.data[i];
        push(&r->deps, copystr(dep, strlen(dep)));
    }
    append(&r->output, temp.output.data, temp.output.len);
    append(&r->messages, temp.messages.data, temp.messages.len);
    r->tokens = temp.tokens;
    r->pp_ns = temp.pp_ns;
    r->compile_ns = temp.compile_ns;
    r->peak = shared ? temp.peak : 0;
    release_unit();
    return r;
}

static void *worker(const char *path) {
    return save_unit(path, true);
}

static size_t largest_worker;

/* All writes and archive decisions stay in command-line order in the parent.
   The same path is used after serial parsing and after a worker returns. */
static void compile(const char *path, Result *r) {
    bool batch = sources > 1;
    Result direct = {0};
    if (!r) {
        translate(path, &direct);
        for (int i = 1; i < direct.deps.len; i++) remember(direct.deps.data[i]);
        r = &direct;
    } else if (r->peak > largest_worker) largest_worker = r->peak;
    if (r->messages.len)
        fwrite(r->messages.data, 1, r->messages.len, stderr);
    Object *obj = r->obj;
    opt.deps = r->deps;
    tokens += r->tokens;
    pp_ns += r->pp_ns;
    compile_ns += r->compile_ns;

    const char *dest = output;
    if (!dest && (mode == ASSEMBLY || mode == OBJECT))
        dest = extension(path, mode == ASSEMBLY ? ".s" : ".o", false);
    if (mode == PREPROCESS && !dest) dest = "-";
    if (mode == ASSEMBLY || mode == OBJECT || mode == PREPROCESS)
        protect_output(dest);
    if (deps) {
        bool named = mode != DEPEND && dest && !eq(dest, "-") && (sources == 1 || mode >= OBJECT);
        const char *target = named ? dest : extension(path, ".o", false);
        if (mode == DEPEND || depfile) {
            dependencies(&common_deps, target);
        } else {
            const char *d = extension(target, ".d", true);
            if (dest && eq(d, dest)) fatal("dependency output conflicts with '%s'", d);
            protect_output(d);
            Buf b = {0};
            dependencies(&b, target);
            write_file(d, b.data, b.len, false);
        }
    }
    if (mode >= OBJECT) unit_arena(batch);
    if (mode == PREPROCESS) {
        write_file(dest, r->output.data, r->output.len, false);
    } else if (mode == ASSEMBLY) write_asm(obj, dest);
    else if (mode == OBJECT && ilp32()) write_i386_obj(obj, dest);
    else if (mode == OBJECT) write_obj(obj, dest);
    else if (mode == LINK || mode == PARTIAL)
        push(&job.inputs, batch && r == &direct ? retain_object(obj) : obj);
    if (batch)
        release_unit();
}

static void finish_link(void) {
    if (mode == LINK && !no_libs) {
        if (static_link) runtime(false);
        else binary_input(find_library("c"), false);
    }
    protect_output(output);
    if (static_link && mode == LINK)
        trim_runtime(&job, builtins[0], builtins[1]);
    Object *obj = merge_objects(&job);
    if (job.relocatable) {
        write_obj(obj, output);
        return;
    }
    job.standalone = !job.shared && (static_link || (no_libs && !job.libs.len));
    if (job.pie && job.standalone)
        fatal("-pie requires dynamic linking");
    if (!job.standalone && !(job.shared && no_libs)) add_wrappers(obj, job.shared);
    write_exe(&job, obj, output);
    for (int i = 0; i < job.libs.len; i++) close_shared(job.libs.data[i]);
}

int main(int argc, char **argv) {
    arguments(argc, argv);
    if (sources > 1) opt.header_cache = NEW(Map);
    int64_t start = now();
    if (mode == LINK && !job.nostart) {
        Object *init = startup(static_link);
        /* The static runtime calls main indirectly through __haya_start.
           Seed archive extraction even if only libmain.a defines it. */
        if (static_link) symbol(init, "main", false)->referenced = true;
        push(&job.inputs, init);
    }
    /* Discover headers in every unit before the first per-source output:
       early.o could be a hard link to a header included only by late.c. */
    bool per_file = mode == ASSEMBLY || mode == OBJECT ||
                    (deps && !depfile && mode != DEPEND);
    void **results = NULL;
    bool parallel = false;
    if (sources > 1 && (per_file || (jobs > 1 && mode <= CHECK))) {
        Vec units = {0};
        for (int i = 0; i < files.len; i++) {
            Input *f = files.data[i];
            if (f->kind == SOURCE) push(&units, (char *)f->path);
        }
        if (jobs > 1 && mode <= CHECK)
            results = parallel_map(&units, jobs, worker);
        parallel = results != NULL;
        if (!results && per_file) results = ARRAY(void *, sources);
        for (int i = 0; results && i < sources; i++) {
            Result *r = results[i];
            if (!r) results[i] = r = save_unit(units.data[i], false);
            for (int j = 1; j < r->deps.len; j++) remember(r->deps.data[j]);
        }
    }
    int64_t ready = now();
    int next = 0;
    for (int i = 0; i < files.len; i++) {
        Input *f = files.data[i];
        if (f->kind == SOURCE) compile(f->path, results ? results[next++] : NULL);
        else if (mode <= PARTIAL) {
            if (f->kind == LIBRARY && static_link && eq(f->path, "c")) {
                runtime(false);
                continue;
            }
            const char *path = f->kind == LIBRARY ? find_library(f->path) : f->path;
            if (!path)
                runtime(true);
            else
                binary_input(path, f->whole);
        }
    }
    if (common_deps.len) {
        const char *d = depfile ? depfile : output ? output : "-";
        protect_output(d);
        write_file(d, common_deps.data, common_deps.len, false);
    }
    if (mode <= PARTIAL) finish_link();
    if (stats) {
        int64_t total = now() - start;
        fprintf(stderr, "haya: %d sources, %zu tokens, %zu KiB peak arena\n",
                sources, tokens, (arena_bytes() + 1023) / 1024);
        if (parallel) {
            fprintf(stderr, "haya: %.3f ms total (%.3f parallel, %.3f finish), "
                    "%zu KiB largest worker arena\n"
                    "haya: %.3f ms preprocess, %.3f ms compile summed across jobs\n",
                    (double)total / 1e6, (double)(ready - start) / 1e6,
                    (double)(total - (ready - start)) / 1e6, (largest_worker + 1023) / 1024,
                    (double)pp_ns / 1e6, (double)compile_ns / 1e6);
        } else {
            fprintf(stderr, "haya: %.3f ms total (%.3f preprocess, %.3f compile, %.3f link and I/O)\n",
                    (double)total / 1e6, (double)pp_ns / 1e6, (double)compile_ns / 1e6,
                    (double)(total - pp_ns - compile_ns) / 1e6);
        }
    }
    return 0;
}
