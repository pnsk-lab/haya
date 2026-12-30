#ifndef TEST_PP_CATALOG_H
#define TEST_PP_CATALOG_H
#include "catalog.h"
#define TEST_PP_CHILD "sub/number.h"
#include TEST_PP_CHILD
#undef TEST_PP_CHILD
enum { catalog_value = CHILD_VALUE + 1 };
#endif
