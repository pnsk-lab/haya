#define ZERO 0
#define DOUBLE(x) ((x) * 2)
#define STEP DOUBLE(5)

#if !defined ZERO || ZERO || !defined(DOUBLE) || DOUBLE || UNKNOWN
#error Check defined with object-like and function-like macros
#endif
#if defined(UNKNOWN) || !defined(STEP) || STEP != 10
#error Macro expansion inside a condition failed
#endif

#if ZERO
#include "must-not-be-opened.h"
#if 1 / 0
#error Nested skipped expression was evaluated
#endif
#define BRANCH 1
#elif STEP < 9
#define BRANCH 2
#elif STEP == 10
#ifndef MAYBE
#define BRANCH 3
#else
#define BRANCH 4
#endif
#else
#define BRANCH 5
#endif

#if 0 && (1 / 0)
#error Logical AND is not short-circuited
#endif
#if !(1 || (1 / 0)) || (0 ? (1 / 0) : 7) != 7
#error A discarded operand was evaluated
#endif
#if (~0 & 7) != 7 || ((0x2a ^ 07) | 2) != 47
#error Bitwise operators or integer literals
#endif
#if (3 + 2 * 4 << 1) != 22 || 81 / 9 % 4 != 1 || (32 >> 2) != 8
#error Precedence and associativity
#endif
#if '\x41' != '\101' || '\0' != 0
#error Character constants
#endif
#if 0xffffffffU + 1U != (1ULL << 32) || 2147483647 + 1 != 2147483648LL
#error Preprocessing arithmetic should use intmax_t and uintmax_t
#endif
#if ((1U << 63) >> 63) != 1 || (1U - 2U) != ~0U || 0U - 1 < 1
#error Unsigned arithmetic and logical right shift
#endif
#if ((1 ? 0 : 1U) - 1) < 0 || ((0 ? 1U : 0) - 1) < 0
#error A discarded operand still affects the type of a conditional expression
#endif
#if (0 ? 0 : 1 ? 2 : 3) != 2
#error Nested conditional expression
#endif

int main(void)
{
    return BRANCH == 3 ? 0 : 1;
}
