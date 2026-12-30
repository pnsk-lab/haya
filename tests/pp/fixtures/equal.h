#ifndef TEST_PP_EQUAL_H
#define TEST_PP_EQUAL_H
static int equal(const char *left, const char *right)
{
    while (*left && *left == *right) {
        ++left;
        ++right;
    }
    return *left == *right;
}
#endif
