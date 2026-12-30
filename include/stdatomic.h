#ifndef __HAYA_STDATOMIC_H
#define __HAYA_STDATOMIC_H

#include <stdint.h>
#include <stddef.h>

/* Haya uses naturally aligned, lock-free integer/pointer atomics on x86-64
   and i686. Operations currently use sequential consistency for all memory
   orders. The plain i386 baseline has no compare-and-exchange instruction. */
#if defined(__ILP32__) && !defined(__i686__)
#define __HAYA_LOCK_FREE 1
#else
#define __HAYA_LOCK_FREE 2
#endif
#define ATOMIC_BOOL_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_CHAR_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_CHAR16_T_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_CHAR32_T_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_WCHAR_T_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_SHORT_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_INT_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_LONG_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_LLONG_LOCK_FREE __HAYA_LOCK_FREE
#define ATOMIC_POINTER_LOCK_FREE __HAYA_LOCK_FREE

typedef enum {
    memory_order_relaxed = 0,
    memory_order_consume = 1,
    memory_order_acquire = 2,
    memory_order_release = 3,
    memory_order_acq_rel = 4,
    memory_order_seq_cst = 5
} memory_order;

typedef _Atomic _Bool atomic_bool;
typedef _Atomic char atomic_char;
typedef _Atomic signed char atomic_schar;
typedef _Atomic unsigned char atomic_uchar;
typedef _Atomic short atomic_short;
typedef _Atomic unsigned short atomic_ushort;
typedef _Atomic int atomic_int;
typedef _Atomic unsigned atomic_uint;
typedef _Atomic long atomic_long;
typedef _Atomic unsigned long atomic_ulong;
typedef _Atomic long long atomic_llong;
typedef _Atomic unsigned long long atomic_ullong;
typedef _Atomic unsigned short atomic_char16_t;
typedef _Atomic unsigned int atomic_char32_t;
typedef _Atomic wchar_t atomic_wchar_t;

typedef _Atomic int_least8_t atomic_int_least8_t;
typedef _Atomic uint_least8_t atomic_uint_least8_t;
typedef _Atomic int_least16_t atomic_int_least16_t;
typedef _Atomic uint_least16_t atomic_uint_least16_t;
typedef _Atomic int_least32_t atomic_int_least32_t;
typedef _Atomic uint_least32_t atomic_uint_least32_t;
typedef _Atomic int_least64_t atomic_int_least64_t;
typedef _Atomic uint_least64_t atomic_uint_least64_t;
typedef _Atomic int_fast8_t atomic_int_fast8_t;
typedef _Atomic uint_fast8_t atomic_uint_fast8_t;
typedef _Atomic int_fast16_t atomic_int_fast16_t;
typedef _Atomic uint_fast16_t atomic_uint_fast16_t;
typedef _Atomic int_fast32_t atomic_int_fast32_t;
typedef _Atomic uint_fast32_t atomic_uint_fast32_t;
typedef _Atomic int_fast64_t atomic_int_fast64_t;
typedef _Atomic uint_fast64_t atomic_uint_fast64_t;
typedef _Atomic intptr_t atomic_intptr_t;
typedef _Atomic uintptr_t atomic_uintptr_t;
typedef _Atomic size_t atomic_size_t;
typedef _Atomic ptrdiff_t atomic_ptrdiff_t;
typedef _Atomic intmax_t atomic_intmax_t;
typedef _Atomic uintmax_t atomic_uintmax_t;

#define ATOMIC_VAR_INIT(value) (value)
#define atomic_init(p, v) __atomic_store_n((p), (v), memory_order_relaxed)
#define kill_dependency(v) (v)
#define atomic_thread_fence(order) __atomic_thread_fence(order)
#define atomic_signal_fence(order) __atomic_signal_fence(order)
#define atomic_is_lock_free(p) __atomic_is_lock_free(sizeof *(p), (p))

#define atomic_load_explicit(p, order) __atomic_load_n((p), (order))
#define atomic_store_explicit(p, v, order) __atomic_store_n((p), (v), (order))
#define atomic_exchange_explicit(p, v, order) __atomic_exchange_n((p), (v), (order))
#define atomic_compare_exchange_strong_explicit(p, e, d, s, f) \
    __atomic_compare_exchange_n((p), (e), (d), 0, (s), (f))
#define atomic_compare_exchange_weak_explicit(p, e, d, s, f) \
    __atomic_compare_exchange_n((p), (e), (d), 1, (s), (f))

#define atomic_load(p) atomic_load_explicit(p, memory_order_seq_cst)
#define atomic_store(p, v) atomic_store_explicit(p, v, memory_order_seq_cst)
#define atomic_exchange(p, v) atomic_exchange_explicit(p, v, memory_order_seq_cst)
#define atomic_compare_exchange_strong(p, e, d) \
    atomic_compare_exchange_strong_explicit(p, e, d, memory_order_seq_cst, memory_order_seq_cst)
#define atomic_compare_exchange_weak(p, e, d) \
    atomic_compare_exchange_weak_explicit(p, e, d, memory_order_seq_cst, memory_order_seq_cst)

/* Pointer arithmetic in the C11 interface is in elements. */
#ifdef __HAYA__
#define atomic_fetch_add_explicit(p, v, order) __c11_atomic_fetch_add((p), (v), (order))
#define atomic_fetch_sub_explicit(p, v, order) __c11_atomic_fetch_sub((p), (v), (order))
#else
#define atomic_fetch_add_explicit(p, v, order) __atomic_fetch_add((p), (v), (order))
#define atomic_fetch_sub_explicit(p, v, order) __atomic_fetch_sub((p), (v), (order))
#endif
#define atomic_fetch_or_explicit(p, v, order) __atomic_fetch_or((p), (v), (order))
#define atomic_fetch_and_explicit(p, v, order) __atomic_fetch_and((p), (v), (order))
#define atomic_fetch_xor_explicit(p, v, order) __atomic_fetch_xor((p), (v), (order))

#define atomic_fetch_add(p, v) atomic_fetch_add_explicit(p, v, memory_order_seq_cst)
#define atomic_fetch_sub(p, v) atomic_fetch_sub_explicit(p, v, memory_order_seq_cst)
#define atomic_fetch_or(p, v) atomic_fetch_or_explicit(p, v, memory_order_seq_cst)
#define atomic_fetch_and(p, v) atomic_fetch_and_explicit(p, v, memory_order_seq_cst)
#define atomic_fetch_xor(p, v) atomic_fetch_xor_explicit(p, v, memory_order_seq_cst)

typedef struct { atomic_bool __value; } atomic_flag;
#define ATOMIC_FLAG_INIT { 0 }
#define atomic_flag_test_and_set_explicit(p, order) atomic_exchange_explicit(&(p)->__value, 1, order)
#define atomic_flag_clear_explicit(p, order) atomic_store_explicit(&(p)->__value, 0, order)
#define atomic_flag_test_and_set(p) atomic_flag_test_and_set_explicit(p, memory_order_seq_cst)
#define atomic_flag_clear(p) atomic_flag_clear_explicit(p, memory_order_seq_cst)
#endif
