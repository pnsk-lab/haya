/* Compile-only so the ABI of the freestanding headers can also be checked
   with a host compiler that lacks 32-bit runtime libraries. */
#include <stddef.h>
#include <limits.h>
#include <stdint.h>
#include <inttypes.h>
#include <float.h>
#include <stdatomic.h>

#define CHECK(e) _Static_assert((e), #e)
#define SAME(e, t) CHECK(_Generic((e), t: 1, default: 0))

#ifdef __ILP32__
#if !defined(__i386__) || defined(__LP64__) || defined(__x86_64__) || defined(__SIZEOF_INT128__)
#error inconsistent i386 predefines
#endif
#if __SIZEOF_LONG__ != 4 || __SIZEOF_POINTER__ != 4 || __SIZEOF_LONG_DOUBLE__ != 12
#error inconsistent i386 sizes
#endif
CHECK(sizeof(max_align_t) == 48);
CHECK(sizeof(PRIx64) == 4 && sizeof(SCNuMAX) == 4);
CHECK(sizeof(PRIdFAST16) == 2 && sizeof(SCNxPTR) == 2);
CHECK(ULONG_MAX == UINT32_MAX && LONG_MIN == INT32_MIN);
CHECK(FLT_EVAL_METHOD == 2);
SAME((size_t)0, unsigned int);
SAME((intptr_t)0, int);
SAME((int64_t)0, long long);
#else
#if !defined(__LP64__) || !defined(__x86_64__) || defined(__i386__) || __SIZEOF_INT128__ != 16
#error inconsistent x86-64 predefines
#endif
CHECK(sizeof(max_align_t) == 32);
CHECK(sizeof(PRIx64) == 3 && sizeof(SCNuMAX) == 3);
CHECK(sizeof(PRIdFAST16) == 3 && sizeof(SCNxPTR) == 3);
CHECK(ULONG_MAX == UINT64_MAX && LONG_MIN == INT64_MIN);
CHECK(FLT_EVAL_METHOD == 0);
SAME((size_t)0, unsigned long);
SAME((intptr_t)0, long);
SAME((int64_t)0, long);
#endif

#if UINT64_C(0xffffffffffffffff) != UINT64_MAX || UINT64_MAX <= UINT32_MAX
#error preprocessor requires the full uintmax_t range in both ABIs
#endif
#if UINTPTR_MAX != SIZE_MAX || PTRDIFF_MAX != INTPTR_MAX || LONG_BIT != __SIZEOF_LONG__ * CHAR_BIT
#error inconsistent limits
#endif
CHECK(_Alignof(max_align_t) == 16);
CHECK(sizeof(wchar_t) == __SIZEOF_WCHAR_T__);
CHECK(sizeof(long double) == __SIZEOF_LONG_DOUBLE__);
CHECK(sizeof(int_fast16_t) == sizeof(void *));
CHECK(INT_FAST32_MIN == INTPTR_MIN && UINT_FAST16_MAX == UINTPTR_MAX);
CHECK(INTMAX_MAX == INT64_MAX && INT64_MIN == LLONG_MIN);
SAME(sizeof(long), size_t);
SAME(offsetof(struct { char ch; long l; }, l), size_t);
SAME(SIZE_MAX, size_t);
SAME(PTRDIFF_MIN, ptrdiff_t);
SAME(UINT64_C(42), uint64_t);
SAME(INTMAX_C(42), intmax_t);
SAME(INT_FAST16_MAX, int_fast16_t);
SAME(L'a', wchar_t);
SAME(L"text"[0], wchar_t);
SAME(WCHAR_MAX + 0, __typeof__(L'a' + 0));
