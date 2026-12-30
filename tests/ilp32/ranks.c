/* The decimal and non-decimal candidate lists differ at each signed limit.
   A suffix U, L, or LL selects a rank before representability is tested. */
#define IS(value, t) _Static_assert(__builtin_types_compatible_p(__typeof__(value), t), #value)
#define CHECK(e) _Static_assert((e), #e)
IS(0, int);
IS(0x80000000, unsigned int);
IS(2147483647, int);
IS(2147483648U, unsigned int);
IS(4294967295u, unsigned int);
IS(0xffffffff, unsigned int);
IS(0x7fffffffL, long);
IS(42ul, unsigned long);
IS(42LLU, unsigned long long);
IS(0xffffffffffffffffULL, unsigned long long);
IS(0x8000000000000000LL, unsigned long long);
IS(0x7fffffffffffffffLL, long long);
IS(L'a', __WCHAR_TYPE__);
IS(L"x"[0], __WCHAR_TYPE__);
IS(U'a', unsigned int);
IS(u'a', unsigned short);

typedef int __attribute__((mode(DI))) di;
typedef int __attribute__((mode(word))) word;
typedef unsigned __attribute__((mode(pointer))) address;
IS((word)0, __PTRDIFF_TYPE__);
IS((address)0, __SIZE_TYPE__);
CHECK(sizeof(di) == 8);
enum large { LARGE_ZERO = 0, LARGE_NEXT = 4294967295UL, LARGE_LIMIT };
enum mixed { MIXED_MIN = -4294967296LL, MIXED_MAX = 2147483648U };
CHECK(LARGE_LIMIT == 4294967296ULL);
CHECK(sizeof(enum large) == 8 && sizeof(enum mixed) == 8);
CHECK(MIXED_MIN + MIXED_MAX == -2147483648LL);

#if 0xffffffffL != 4294967295 || 0xffffffffUL + 1 != 4294967296ULL
#error intmax_t is 64 bits in the preprocessor
#endif

#ifdef __ILP32__
IS(2147483648, long long);
IS(0x80000000L, unsigned long);
IS(2147483648L, long long);
IS(4294967296, long long);
IS(4294967296ul, unsigned long long);
IS(0x100000000u, unsigned long long);
IS(0x100000000L, long long);
IS(0x8000000000000000, unsigned long long);
IS((enum large)0, unsigned long long);
IS((enum mixed)0, long long);
IS((di)0, long long);
typedef int __attribute__((regparm(0))) stack_call(int);
typedef int __attribute__((regparm(3))) register_call(int);
typedef int (__attribute__((__regparm__(3))) *register_ptr)(int);
CHECK(!__builtin_types_compatible_p(stack_call, register_call));
CHECK(__builtin_types_compatible_p(register_call *, register_ptr));
#else
IS(2147483648, long);
IS(0x80000000L, long);
IS(2147483648L, long);
IS(4294967296, long);
IS(4294967296ul, unsigned long);
IS(0x100000000u, unsigned long);
IS(0x100000000L, long);
IS(0x8000000000000000, unsigned long);
IS((enum large)0, unsigned long);
IS((enum mixed)0, long);
IS((di)0, long);
#endif
