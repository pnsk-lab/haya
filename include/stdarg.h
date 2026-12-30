#ifndef __HAYA_STDARG_H
#define __HAYA_STDARG_H

/* Compatibility with Haya bootstrap compilers predating the built-in type. */
#if defined(__HAYA__) && !defined(__HAYA_BUILTIN_VA_LIST__)
typedef struct __haya_va_tag {
    unsigned gp_offset;
    unsigned fp_offset;
    void *overflow_arg_area;
    void *reg_save_area;
} __builtin_va_list[1];
#endif

typedef __builtin_va_list va_list;
#ifndef __GNUC_VA_LIST
#define __GNUC_VA_LIST
typedef va_list __gnuc_va_list;
#endif

#define va_start(ap, last) __builtin_va_start((ap), last)
#define va_arg(ap, type) __builtin_va_arg((ap), type)
#define va_end(ap) __builtin_va_end((ap))
#define va_copy(to, from) __builtin_va_copy((to), (from))
#define __va_copy(to, from) va_copy(to, from)

#endif
