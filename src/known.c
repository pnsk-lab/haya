#include "ast.h"

/* Return an upper bound on the bits that may be one, including the
   sign extension of a narrow value. A zero bit is a proof, a set bit
   conveys no information. Bound the walk so a long chain of masks can
   never force the optimizer to rescan the entire function. */
static uint64_t normalized(uint64_t bits, Type *ty) {
    if (ty->kind == TY_BOOL)
        return bits != 0;
    if (ty->size >= 8)
        return bits;
    unsigned width = (unsigned)ty->size * 8;
    uint64_t mask = (1ULL << width) - 1;
    if (!ty->is_unsigned && (bits & (1ULL << (width - 1))))
        return bits | ~mask;
    return bits & mask;
}

static uint64_t may_set(Node *n, int *budget) {
    if (!n || --*budget < 0 || !integer(n->ty) || int128(n->ty))
        return UINT64_MAX;
    uint64_t mask;
    switch (n->kind) {
    case N_INT:
        return (uint64_t)n->val;
    case N_VAR:
        mask = n->var->sym ? UINT64_MAX : ~n->var->known_zero;
        break;
    case N_CAST:
        mask = may_set(n->lhs, budget);
        break;
    case N_COMMA:
        mask = may_set(n->rhs, budget);
        break;
    case N_COND:
        mask = may_set(n->ctrl->then, budget);
        mask |= may_set(n->ctrl->els, budget);
        break;
    case N_ADD: case N_SUB: {
        if (n->rhs->kind == N_INT && !n->rhs->val) {
            mask = may_set(n->lhs, budget);
            break;
        }
        if (n->kind == N_ADD && n->lhs->kind == N_INT && !n->lhs->val) {
            mask = may_set(n->rhs, budget);
            break;
        }
        /* Combining the arms before applying the offset loses carries
           and borrows. Evaluate the two literal alternatives separately. */
        Node *choice = n->lhs;
        if (choice->kind != N_COND || n->rhs->kind != N_INT ||
            choice->ctrl->then->kind != N_INT || choice->ctrl->els->kind != N_INT)
            return UINT64_MAX;
        uint64_t offset = (uint64_t)n->rhs->val;
        if (n->kind == N_SUB)
            offset = 0 - offset;
        mask = ((uint64_t)choice->ctrl->then->val + offset) |
               ((uint64_t)choice->ctrl->els->val + offset);
        break;
    }
    case N_BITAND:
        mask = may_set(n->lhs, budget);
        mask &= may_set(n->rhs, budget);
        break;
    case N_BITOR: case N_BITXOR:
        mask = may_set(n->lhs, budget);
        mask |= may_set(n->rhs, budget);
        break;
    case N_SHL: case N_SHR: {
        if (n->rhs->kind != N_INT || (uint64_t)n->rhs->val >= 64)
            return UINT64_MAX;
        int k = (int)n->rhs->val;
        uint64_t a = may_set(n->lhs, budget);
        if (n->kind == N_SHL)
            mask = a << k;
        else if (n->ty->is_unsigned)
            mask = a >> k;
        else
            mask = (uint64_t)((int64_t)a >> k);
        break;
    }
    case N_EQ: case N_NE: case N_LT: case N_LE: case N_GT: case N_GE:
    case N_NOT: case N_LAND: case N_LOR:
        return 1;
    default:
        mask = UINT64_MAX;
        break;
    }
    return normalized(mask, n->ty);
}

uint64_t possible_bits(Node *n) {
    int budget = 48;
    return may_set(n, &budget);
}
