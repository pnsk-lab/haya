#ifndef HAYA_PARSE_H
#define HAYA_PARSE_H
#include "ast.h"
#include "literals.h"

/* Array qualifiers reside on the element type at every dimension. Stop
   before stripping a pointer, whose target can have different qualifiers. */
static inline Type *object_element(Type *ty) {
    while (ty->kind == TY_ARRAY)
        ty = ty->base;
    return ty;
}

typedef struct Binding Binding;
typedef struct Scope Scope;
/* Even levels are lexical scopes. Odd levels are distinct, nested sets
   of parameters and automatic variables made during call expansion. */
struct HomeScope {
    int level;
    int next;
};
struct Binding {
    Var *var;
    Type *alias;
    bool is_enum;
    Type *enum_ty;
    int64_t enum_val;
    Token *tok;
};
typedef struct {
    Token *tok;
    Object *obj;
    Function *fn;       /* NULL at file scope */
    Scope *scope;
    int pack;
    Buf visibility; /* stack of active GCC visibility directives */
    Node *sw;
    struct VlaScope *vla, *break_vla, *continue_vla, *switch_vla;
    struct GotoUse *gotos;
    int loops;
    int unevaluated;
    int serial;
    Map globals, strings;
    Token *last_name;    /* repeated lookup during a type/expression decision */
    Binding *last_binding;
    Vec file_vars, deferred;
    Vec asm_origins;   /* Token * for file-scope assembly diagnostics */
    Vec asm_templates; /* inline templates with possible raw symbol references */
    Node *retained; /* local static retention markers for the current function */
    bool has_retained;
    bool mandatory; /* GNU always_inline in this TU */
    int depth;
} Parser;

enum { ABI_DEFAULT, ABI_SYSV, ABI_MS };
typedef struct {
    bool is_static, is_extern, is_typedef, is_inline, is_noreturn;
    bool noreturn_attr;   /* GNU attribute also accepted on function pointers */
    bool is_auto, is_register, packed, weak, has_visibility, unused;
    unsigned char visibility;
    bool ctor, dtor, keep;
    bool has_alignas, is_tls;
    int align;
    char *asm_name;
    char *section_name, *alias;
    Token *mode;
    Token *cleanup;
    bool infer_type;
    bool transparent;
    bool always_inline, noinline, gnu_inline;
    unsigned char indirect_branch, function_return, tls_model;
    unsigned char regparm; /* explicit i386 register parameter count + 1 */
    unsigned char abi;     /* explicit x86-64 calling convention */
} Attr;

/* parse.c: lexical helpers, scopes, declarations, statements */
void parse(Object *obj, Token *tokens);
void bind_builtin_types(Parser *p);
Node *infer_initializer(Parser *p, Type **ty, Token *name);
bool eat(Parser *p, int kind);
bool keyword(Parser *p, const char *s); /* consume spelling s if present */
Token *expect(Parser *p, int kind); /* returns consumed token */
Token *ident(Parser *p); /* requires identifier and consumes it */
void enter_scope(Parser *p);
void leave_scope(Parser *p);
Binding *lookup(Parser *p, Token *name);
Binding *bind_name(Parser *p, Token *name); /* fresh, checks duplicate */
Type *lookup_tag(Parser *p, Token *name, bool current_only);
void bind_tag(Parser *p, Token *name, Type *ty);
Var *local_var(Parser *p, Token *name, Type *ty); /* registers in fn locals, does NOT bind; name optional */
Var *static_var(Parser *p, Token *name, Type *ty); /* anonymous static storage, no alloc yet */
Var *declare_extern(Parser *p, Token *name, Type *ty); /* creates or finds global, binds */
Var *string_var(Parser *p, StringLit *s, Token *where); /* initialized in rodata */
Node *local_declaration(Parser *p, bool for_init); /* consumes ;, returns one statement or NULL */
Node *function_block(Parser *p); /* like block but no new scope; in stmt.c */
Node *block(Parser *p); /* GNU statement expression: consumes { ... }, new scope */
Label *statement_label(Parser *p, Token *t);
bool asm_keyword(Token *t);
void file_asm(Parser *p);
void assemble_file(Parser *p);
void static_assertion(Parser *p); /* consumes keyword through ; */
void mark_vla(Parser *p, Node *allocation); /* N_VLA, or NULL for typedef or pointer */
void mark_cleanup(Parser *p, Var *v, Token *name);
bool variably_modified(Type *ty);
Node *setup_vla(Parser *p, Type *ty, Token *where); /* computes hidden size vars, returns optional expression */

/* decl.c. specifiers parses declaration specifiers; with NULL Attr no storage classes allowed.
   declarator consumes one declarator incl attributes, abstract allows no name.
   Param.var = placeholder named Var for VLA references, not part of fn locals until definition.
   type_name_at consumes a type name, e.g. after '('; does not consume ')'. */
bool reserved(Token *t);
bool starts_type(Parser *p, Token *t);
Type *specifiers(Parser *p, Attr *attr);
Type *declarator(Parser *p, Type *base, Token **name, bool abstract, Attr *attr);
Type *type_name_at(Parser *p);
void attributes(Parser *p, Attr *attr);
static inline bool pragma_token(Token *t) {
    return t->kind == TK_PACK || t->kind == TK_VISIBILITY;
}
void handle_pragma(Parser *p);

/* sema.c: build typed nodes. */
Node *node(NodeKind kind, Type *ty, Token *where);
Node *num(int64_t value, Type *ty, Token *where);
Node *real_num(long double value, Type *ty, Token *where);
Node *ref_var(Var *v, Token *where);
Node *cast(Node *expr, Type *ty); /* explicit, may optimize out identical type */
Node *decay(Node *expr);
Node *truth(Node *expr); /* decay, check scalar, return scalar */
Node *unary(NodeKind kind, Node *expr, Token *where);
Node *binary(NodeKind kind, Node *a, Node *b, Token *where);
Node *member(Node *base, Field *field, Token *where);
Node *convert_assign(Type *ty, Node *expr, Token *where); /* implicit assignment incl return/param */
Node *convert_argument(Parser *p, Type *ty, Node *expr, Token *where);
Node *union_cast(Parser *p, Type *ty, Node *expr, Token *where);
Node *assignment(Node *lhs, Node *rhs, Token *where, bool init); /* allow const during init */
Node *update(NodeKind op, Node *lhs, Node *rhs, bool post, Token *where);
Node *conditional(Node *cond, Node *a, Node *b, Token *where);
Node *comma(Node *a, Node *b, Token *where); /* NULL either side => other */
Node *size_expr(Type *ty, Token *where);
bool lvalue(Node *expr);

/* expr.c */
Node *complex_pair(Node *real, Node *imag, Token *where);
Node *complex_part(Node *arg, bool imag, Token *where);
Node *expression(Parser *p); /* comma */
Node *assign_expr(Parser *p);
Node *cond_expr(Parser *p);
Node *cast_expr(Parser *p);
Node *builtin_expr(Parser *p); /* builtins.c: starts at id, returns NULL if unrecognized */
Node *gnu_builtin(Parser *p, Token *t, const char *name); /* builtin_ext.c: inside '(' */
Node *parse_call(Parser *p, Node *callee); /* consumes (args) */

/* eval.c: eval always returns normalized constant at expression type.
   sym != NULL => base symbol plus integer byte addend. */
typedef struct { int64_t i; uint64_t hi; long double f, im; Symbol *sym; } Constant;
bool evaluate(Node *expr, Constant *out);
bool integer_constant(Node *n, Constant *out);
bool integer_argument(Node *n, int64_t *value); /* bounded pure integer subtree */
bool const_truth(Parser *p);
bool eval128(NodeKind op, Type *from, Type *to, Constant *v, Constant *rhs);
int64_t const_expr(Parser *p); /* parse and require integer constant expression */

/* init.c: consumes after '=', allocates initialized data and updates sym for
   static storage. Updates v->ty if incomplete. Local result is an expression
   (possibly comma tree), or NULL. Compound literal consumes starting at '{'. */
Node *initializer(Parser *p, Var *v);
Node *compound_literal(Parser *p, Type *ty, Token *where);
#endif
