#ifndef HAYA_AST_H
#define HAYA_AST_H

#include "object.h"

typedef struct Type Type;
typedef struct Field Field;
typedef struct Param Param;
typedef struct Var Var;
typedef struct Node Node;
typedef struct Function Function;
typedef struct Label Label;

typedef enum {
    TY_VOID, TY_BOOL, TY_CHAR, TY_SCHAR, TY_UCHAR, TY_SHORT, TY_USHORT,
    TY_INT, TY_UINT, TY_LONG, TY_ULONG, TY_LLONG, TY_ULLONG,
    TY_I128, TY_U128, TY_FLOAT, TY_DOUBLE, TY_LDOUBLE, TY_ENUM,
    TY_PTR, TY_ARRAY, TY_FUNC, TY_STRUCT, TY_UNION,
    TY_CFLOAT, TY_CDOUBLE, TY_CLDOUBLE
} TypeKind;

struct Type {
    TypeKind kind;
    int align;
    int64_t size;         /* -1 incomplete, 0 runtime VLA */
    bool is_unsigned;
    bool is_const, is_volatile, is_atomic, is_restrict;
    union {
        bool variadic;    /* function */
        bool transparent; /* GNU transparent union parameter */
    };
    union {
        bool oldstyle;    /* function without a prototype */
        bool flexible;    /* record contains a flexible array, possibly via a union */
        bool explicit_align; /* primitive or array typedef with alignment request */
    };
    bool packed;
    Type *base;           /* pointer target, array element, return type, enum underlying type */
    union {
        int64_t len;      /* array elements; -1 incomplete, -2 VLA */
        bool ms_cursor;   /* pointer spelled __builtin_ms_va_list */
        struct {
            int regparm;  /* i386 function ABI: 0..3 register parameters */
            bool explicit_regparm;
            bool ms_abi;  /* x86-64 function uses the Microsoft convention */
            bool explicit_abi;
        };
    };
    Field *fields;        /* aggregate */
    union {
        Param *params;    /* function */
        Node *vla_setup;  /* typeof expression on a variably modified object */
    };
    Token *tag;           /* optional */
    Type *origin;         /* canonical type when qualified */
    Type *copies;        /* pending qualified copies of incomplete records */
    union {
        Node *vla_len;    /* count expression for VLA, if any */
        struct Scope *param_scope; /* parameter/tag bindings of function */
    };
    Var *vla_size;        /* hidden local, total in bytes for variably-sized array */
};
struct Field {
    Field *next;
    Type *ty;
    Token *name;          /* NULL anonymous or unnamed bit-field */
    int64_t offset;       /* byte offset from start of struct */
    int align;            /* effective alignment after layout, requested before */
    bool packed;
    bool bitfield;
    int bit_offset;       /* bit offset within first addressed byte, 0..7 */
    int bit_width;
};
struct Param {
    Param *next;
    Type *ty;
    Token *name;
    Var *var;             /* if present, use when entering function body */
    Node *bound;          /* outer parameter array bound, evaluated at entry */
    bool star;            /* [*] bound is valid only in prototypes */
};
extern Type *ty_void, *ty_bool, *ty_char, *ty_schar, *ty_uchar, *ty_short,
            *ty_ushort, *ty_int, *ty_uint, *ty_long, *ty_ulong, *ty_llong,
            *ty_ullong, *ty_i128, *ty_u128, *ty_float, *ty_double, *ty_ldouble;
extern Type *ty_cfloat, *ty_cdouble, *ty_cldouble;
static inline Type *size_type(void) { return ilp32() ? ty_uint : ty_ulong; }
static inline Type *ptrdiff_type(void) { return ilp32() ? ty_int : ty_long; }
void init_ilp32_types(void);
int preferred_align(Type *ty);
bool integer(Type *ty);
bool floating(Type *ty);  /* real floating point */
static inline bool is_complex(Type *ty) {
    return ty->kind >= TY_CFLOAT && ty->kind <= TY_CLDOUBLE;
}
Type *complex_of(Type *real);  /* corresponding complex type, .base is the real type */
bool arithmetic(Type *ty);
bool scalar(Type *ty);
bool aggregate(Type *ty);  /* struct or union */
/* These values are represented by a pointer internally. Complex values
   remain scalars in the C type system. */
static inline bool int128(Type *ty) {
    return ty->kind == TY_I128 || ty->kind == TY_U128;
}
static inline bool indirect_value(Type *ty) {
    return is_complex(ty) || int128(ty) || aggregate(ty);
}
bool variably_sized(Type *ty);
Type *new_type(TypeKind kind, int64_t size, int align);
Type *copy_type(Type *ty);
Type *pointer_to(Type *ty);
Type *array_of(Type *ty, int64_t len);
Type *function_of(Type *ret);
Type *decayed(Type *ty);
Type *unqualified(Type *ty);
Type *promote(Type *ty);
Type *common_type(Type *a, Type *b); /* usual arithmetic conversions */
bool compatible(Type *a, Type *b); /* ignores outer qualifiers */
char *type_name(Type *ty);
void complete_type(Type *ty);
void layout_record(Type *ty, int pack, int requested_align, Token *where);
Field *find_field(Type *ty, Token *name); /* synthesize flattened offset for anonymous subobjects; NULL if missing */

struct Var {
    union {
        Var *next;        /* linked list of automatic locals */
        Reloc *pointer_init; /* immutable local static pointer, if sym != NULL */
    };
    char *name;           /* may be NULL on anonymous temporaries */
    Type *ty;
    Token *tok;
    Symbol *sym;          /* non-NULL for global, static, extern and function */
    int align;
    int offset;           /* backend, positive distance below rbp */
    int reg;              /* 0 = memory, RBX or R9..R15 = promoted */
    bool defined, tentative, used, is_inline;
    bool external_def, keep;  /* inline linkage and attribute((used)) */
    struct HomeScope *space; /* declaration block for scalar stack reuse */
    Var *shared;          /* earlier local with a disjoint lifetime */
    bool address_taken;
    bool always_inline, noinline, gnu_inline;
    unsigned char indirect_branch, function_return;
    char *asm_register; /* local register variable in a GNU asm operand */
    bool is_param;
    bool param_assigned;
    bool is_register;     /* address may not be taken */
    bool is_vla;
    bool has_integer_init;
    union {
        uint64_t known_zero;  /* bits known clear at every load of an automatic */
        int64_t integer_init; /* value of a private immutable static integer */
    };
};
static inline unsigned char indirect_mode(Var *fn) {
    return fn->indirect_branch ? fn->indirect_branch : opt.indirect_branch;
}
struct Label {
    Token *tok;
    int id;               /* reserved for codegen */
    Symbol *sym;          /* address taken by &&label or asm goto */
    bool defined;
    bool asm_only;        /* no computed goto can reach this symbol */
    void *aux;
    struct VlaScope *vla; /* lexical context for jumps */
};

typedef enum {
    N_NOP, N_INT, N_FLOAT, N_COMPLEX, N_VAR,
    N_CAST, N_NEG, N_NOT, N_BITNOT, N_ADDR, N_DEREF, N_MEMBER,
    N_ADD, N_SUB, N_MUL, N_DIV, N_MOD, N_SHL, N_SHR, N_BITAND, N_BITOR, N_BITXOR,
    N_EQ, N_NE, N_LT, N_LE, N_GT, N_GE, N_LAND, N_LOR,
    N_ASSIGN, N_UPDATE, N_COND, N_COMMA, N_CALL, N_STMT_EXPR, N_COMPOUND,
    N_ZERO, N_COPY, N_ALLOCA, N_VLA,
    N_VA_START, N_VA_ARG, N_VA_END, N_VA_COPY,
    N_BUILTIN,
    N_BLOCK, N_EXPR, N_RETURN, N_IF, N_FOR, N_DO, N_SWITCH, N_CASE,
    N_BREAK, N_CONTINUE, N_GOTO, N_LABEL, N_ASM, N_LABEL_ADDR, N_INDIRECT_GOTO,
    N_RETAIN              /* preserve a local static if this body is emitted */
} NodeKind;

typedef enum {
    BI_ISNAN, BI_ISINF, BI_ISFINITE, BI_SIGNBIT, BI_FABS, BI_SQRT,
    BI_BSWAP, BI_CLZ, BI_CTZ, BI_FFS, BI_POPCOUNT, BI_TRAP,
    BI_ATOMIC_LOAD, BI_ATOMIC_STORE, BI_ATOMIC_XCHG, BI_ATOMIC_CAS,
    BI_ATOMIC_ADD, BI_ATOMIC_SUB, BI_ATOMIC_AND, BI_ATOMIC_OR, BI_ATOMIC_XOR, BI_FENCE,
    BI_OVERFLOW, BI_OVERFLOW_P, BI_RETURN_ADDRESS, BI_FRAME_ADDRESS, BI_CONSTANT_P, BI_OBJECT_SIZE, BI_PREFETCH
} Builtin;

/* Most nodes need two children or fewer. Keeping the uncommon control
   operands out of line lets an ordinary node fit a 64-byte cache line. */
typedef struct {
    Node *cond, *then, *els;
    Node *init, *inc;
    Node *cases, *defcase;
} Control;

typedef struct {
    int64_t lo, hi;          /* inclusive */
    Node *next;
    Label *target;
} Case;

typedef struct {
    char *name;         /* optional symbolic operand name */
    char *constraint;
    Node *expr;
} AsmOperand;
typedef struct {
    char *name;
    Label *label;
} AsmTarget;
typedef struct {
    char *text;
    bool extended, is_volatile, is_goto, is_inline;
    int outputs, inputs;
    AsmOperand *operands; /* outputs followed by inputs */
    Vec clobbers;         /* char * */
    int nlabels;
    AsmTarget *labels;
} InlineAsm;

struct Node {
    NodeKind kind;
    NodeKind op;          /* N_UPDATE binary op */
    Type *ty;
    Token *tok;
    Node *next;           /* statement list, or N_CALL/N_BUILTIN argument list */
    Node *lhs, *rhs;
    union {
        struct { int64_t val; uint64_t hi; }; /* N_INT: low word, optional high word */
        long double fval; /* N_FLOAT */
        Var *var;         /* N_VAR, N_VLA, N_RETAIN */
        Field *field;     /* N_MEMBER */
        Label *label;     /* N_GOTO/N_LABEL */
        Builtin builtin;  /* N_BUILTIN */
        size_t bytes;     /* N_ZERO, N_COPY */
        struct {
            Type *calc;   /* N_UPDATE, cast lhs to calc, binary with rhs, cast back */
            bool post;    /* returns old value */
        };
        struct {
            Node *body;      /* N_BLOCK, N_STMT_EXPR, N_FOR, N_DO, N_SWITCH */
            Control *ctrl;   /* N_IF, N_COND, N_FOR, N_DO, N_SWITCH */
        };
        Case *arm;            /* N_CASE */
        InlineAsm *assembly;  /* N_ASM */
    };
};

/* Typed AST contract. Every expression has ty including void.
   Binary operands are already converted, and pointer arithmetic is in BYTES.
   N_COMPLEX.lhs and .rhs are real and imaginary expressions of ty->base.
   N_MEMBER.lhs is an aggregate or complex (component offsets 0 and base->size). N_CALL.lhs is a pointer-to-function and
   .rhs the argument list in source order. Aggregate values represented by
   addresses. N_ZERO.lhs = lvalue, N_COPY.lhs = lvalue, .rhs = source lvalue
   or pointer, .bytes = byte count. N_VLA.var receives pointer to .lhs bytes.
   N_VA_*.lhs points to a va_list, .rhs on COPY points to source list.
   N_BUILTIN.lhs is the first argument linked through next.
   N_EXPR, N_RETURN use lhs. N_FOR.init = optional statement, .inc = expression.
   N_CASE, N_LABEL have .lhs = nested statement. N_BLOCK.body = statement list.
   N_STMT_EXPR.body is a statement list ending with N_EXPR if non-void.
   Optional .rhs=N_VAR names a saved stack pointer: N_VLA saves before
   allocation, N_BLOCK/N_FOR/N_STMT_EXPR restore on completion and
   N_GOTO/N_BREAK/N_CONTINUE restore before transferring control. */
struct Function {
    Var *var;
    Var *locals;
    Node *body;           /* N_BLOCK */
    Map labels;
    Vec label_list;
    bool has_asm;
    bool has_return;      /* includes returns inside statement expressions */
    bool uses_va;
    bool calls;           /* may clobber volatile registers */
    bool realign;         /* temporary storage needs stronger alignment */
    Var *func_name;     /* cached __func__ */
    char *caller_section; /* optional placement of an out-of-line private helper */
};
typedef struct {
    Node *call;
    Symbol *target;
    bool forward; /* all arguments already in place */
    bool loop;    /* branch back to parameter setup */
} Sibling;
void find_sibling(Function *fn, Sibling *tail);
bool fold_builtin(Node *n, int64_t *value);
Symbol *function_address(Node *n);
void expand_calls(Function *fn);
void infer_noreturn(Vec *functions);
void constant_functions(Object *obj, Vec *deferred);
Node *constant_loop(Object *obj, Function *fn);
bool constant_guard(Function *fn, Node *call);
void fold_table_member(Object *obj, Node *n);
void specialize_calls(Object *obj, Vec *deferred);
Function *clone_function(Function *fn);
void codegen(Object *obj, Function *fn);
void codegen_i386(Object *obj, Function *fn);
bool inline_call(Function *fn, Node *call);
void propagate_constants(Function *fn);
Node *fixed_result(Node *n, int depth);
uint64_t possible_bits(Node *n);
void optimize_function(Function *fn);
#endif
