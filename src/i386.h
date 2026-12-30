#ifndef HAYA_I386_H
#define HAYA_I386_H

#include "parse.h"

/* Freestanding i386 System V, assembled as .code32 or .code16gcc.
   Scalars in EAX, 64-bit integers in EDX:EAX, records by address in EAX.
   Expressions may clobber EAX, ECX, EDX, EBX, ESI, EDI. Mark use of any
   callee-saved register before writing it. ESP is not a scratch register. */
enum { I_BX = 1, I_SI = 2, I_DI = 4 };
typedef struct {
    Object *obj;
    Function *fn;
    Buf out;
    unsigned saves;      /* union of I_* flags */
    int used, high, live; /* automatic storage, maximum frame, long-lived temps */
    int depth;
    int labels;
    bool dynamic, needs_frame;
    int sp;              /* bytes pushed on top of aligned base, for call padding */
    int sret;            /* hidden structure-return pointer home, EBP displacement */
    int varargs;         /* EBP displacement of first variable argument */
    int ret_pop;         /* bytes callee pops on return */
    int got;             /* EBP displacement of cached GOT base in PIC code */
    const char *thunk;
    const char *done, *brk, *cont;
} I386;

#define i_emit(g, ...) prints(&(g)->out, __VA_ARGS__)
void codegen_i386(Object *obj, Function *fn);
int i_align(void);
const char *i_compare(I386 *g, Node *n, bool yes);
int i_slot(I386 *g, int size, int align); /* returns signed EBP displacement */
const char *i_frame(int disp);            /* -4(%ebp), 8(%ebp), ... */
const char *i_symbol(Symbol *s);          /* marks reference */
const char *i_got(I386 *g);
void i_pic_addr(I386 *g, const char *name, bool local);
const char *i_new_label(I386 *g);
const char *i_label(I386 *g, Label *label);
void i_stmt(I386 *g, Node *n);
void i_branch(I386 *g, Node *n, const char *dest, bool yes);
void i_expr(I386 *g, Node *n);
void i_discard(I386 *g, Node *n);
void i_cast(I386 *g, Type *from, Type *to);
void i_binary(I386 *g, NodeKind op, Type *ty, Node *rhs); /* lhs in result regs */
void i_wide(I386 *g, NodeKind op, Type *ty, Node *rhs);   /* 64-bit binary */
void i_checked_wide(I386 *g, Node *n, Type *out, int bits, const char *ptr);
void i_addr(I386 *g, Node *n); /* address to EAX */
const char *i_memory(Node *n, int extra); /* direct operand or NULL, no code */
const char *i_pointer_slot(Node *n, int *disp); /* indirect base stored at known address */
void i_load(I386 *g, Type *ty, const char *mem);
void i_store(I386 *g, Type *ty, const char *mem);
void i_read(I386 *g, Node *n); /* lvalue to result registers, including bit-fields */
void i_assign(I386 *g, Node *n, bool discard); /* N_ASSIGN, N_UPDATE, N_ZERO, N_COPY */
void i_params(I386 *g); /* set argument homes and emit incoming stores */
void i_call(I386 *g, Node *n);
void i_indirect(I386 *g, bool call); /* callback in ESI, computed goto in EAX */
void i_return(I386 *g, Node *value); /* set return registers only */
void i_va(I386 *g, Node *n);
void i_asm(I386 *g, Node *n);
void i_builtin(I386 *g, Node *n);
void i_atomic_builtin(I386 *g, Node *n);

#endif
