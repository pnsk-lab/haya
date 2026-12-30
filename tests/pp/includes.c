#include "fixtures/equal.h"
#define CATALOG "fixtures/catalog.h"
#define STRING(x) #x

#line 500 "owner.c"
#include CATALOG
enum { after_include = __LINE__ };
#include STRING(fixtures/catalog.h)
enum { after_guard = CALLER_LINE };
static const char *owner_file = __FILE__;

#ifdef TEST_PP_CHILD
#error A nested include helper leaked into the caller
#endif

/* Reuse the same header with two different replacement lists. */
enum {
#define ROW(key, value) key = value,
#include "fixtures/rows.h"
#undef ROW
    sum = 0
#define ROW(key, value) + key
#include "fixtures/rows.h"
#undef ROW
};

int main(void)
{
    if (catalog_value != 30 || CHILD_VALUE != 29) return 1;
    if (child_line != 42 || !equal(child_file, "node.h")) return 2;
    if (after_include != 501 || after_guard != 503) return 3;
    if (!equal(owner_file, "owner.c")) return 4;
    if (red != 3 || green != 7 || blue != 13 || sum != 23) return 5;
    return 0;
}
