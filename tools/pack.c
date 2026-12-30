/* Build the resources object with Haya's own ELF writer. No objcopy,
   assembler or generation of large C literals is required. */
#include "object.h"

static int compare_names(const void *a, const void *b) {
    const char *const *left = a;
    const char *const *right = b;
    return strcmp(*left, *right);
}

int main(int argc, char **argv) {
    if (argc < 3)
        fatal("usage: pack output.o input ...");
    uint32_t count = (uint32_t)(argc - 2);
    char **names = argv + 2;
    qsort(names, count, sizeof(char *), compare_names);
    Object *obj = new_object("<built-in files>");
    Symbol *sym = symbol(obj, "haya_bundle", false);
    sym->kind = SYM_OBJECT;
    sym->sec = SEC_RODATA;
    Buf *out = &obj->sec[SEC_RODATA].buf;
    sym->value = section_alloc(obj, SEC_RODATA, 4 + count * 12, 4);
    memcpy(out->data, &count, sizeof(count));
    for (uint32_t i = 0; i < count; i++) {
        const char *name = names[i];
        size_t size;
        unsigned char *data = read_file(name, &size);
        if (!data)
            fatal("%s: %s", name, strerror(errno));
        size_t n = strlen(name) + 1;
        if (size + n + out->len > INT32_MAX)
            fatal("resources exceed the small code model");
        uint32_t record[3];
        record[0] = (uint32_t)out->len;
        append(out, name, n);
        pad(out, 8);
        record[1] = (uint32_t)out->len;
        record[2] = (uint32_t)size;
        append(out, data, size);
        memcpy(out->data + 4 + i * sizeof(record), record, sizeof(record));
    }
    sym->size = out->len;
    write_obj(obj, argv[1]);
    return 0;
}
