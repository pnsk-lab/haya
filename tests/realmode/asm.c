/* GNU i386 templates used with 32-bit operands, including .code16gcc. */
#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
typedef unsigned U;
typedef unsigned long long Pair;

static U add(U a, U b) {
    U sum;
    asm ("add%z[result] %[left], %[result]"
         : [result] "=&r"(sum) : [left] "r"(a), "[result]"(b) : "cc");
    return sum;
}

static U choose(U x) {
    U out;
    asm ("movl %1, %0" : "=a,r"(out) : "I,r"(x));
    return out;
}

static U quotient(U low, U high, U divisor, U *rem) {
    U q;
    asm ("divl %2" : "=a"(q), "=d"(*rem)
         : "rm"(divisor), "0"(low), "1"(high) : "cc");
    return q;
}

static int branch(int n) {
    asm goto ("incl %0; cmpl $42, %0; je %l[match]" : "+r"(n) : : "cc" : match);
    return n - 2;
match:
    return n + 2;
}

static _Bool bit(const U *ptr, int shift) {
    _Bool set;
    asm ("btl %2, %1" : "=@ccc"(set) : "m"(*ptr), "Ir"(shift));
    return set;
}

static int equal(const void *a, const void *b, U n) {
    int ok;
    asm volatile ("cld; repe; cmpsb" : "=@cce"(ok), "+D"(a), "+S"(b), "+c"(n));
    return ok;
}

int main(void) {
    CHECK(add(39, 3) == 42 && choose(9) == 9 && choose(1024) == 1024);
    CHECK(branch(41) == 44 && branch(42) == 41);
    U rem;
    CHECK(quotient(77, 2, 3, &rem) == 2863311556u && rem == 1);

    U a[3] = {7, 10, 50}, *p = a;
    asm volatile ("incl %0" : "+m"(*p++) : : "cc");
    asm volatile ("addl %1, %0" : "+r"(*p++) : "i"(32) : "cc");
    asm volatile ("movl %1, %0" : "=m"(*p++) : "r"(81));
    CHECK(p == a+3 && a[0] == 8 && a[1] == 42 && a[2] == 81);
    CHECK(bit(a, 3) && !bit(a, 0));
    CHECK(equal("abcd", "abce", 3) && !equal("abcd", "abce", 4));

    U less, same;
    asm ("cmpl %3, %2" : "=@ccl"(less), "=@cce"(same) : "r"(a[0]), "r"(a[1]));
    CHECK(less == 1 && same == 0);
    U x = 0x12ab67fe;
    asm ("xchgb %h0, %b0" : "+Q"(x));
    CHECK(x == 0x12abfe67);
    asm volatile ("jmp .Ltmp%=; .Ltmp%=: {incl %0|inc %0}" : "+r"(x) : : "cc");
    CHECK(x == 0x12abfe68);

    Pair value = 0x12345678ffffffffull;
    asm ("addl $1, %%eax; adcl $1, %%edx" : "+A"(value) : : "cc");
    CHECK(value == 0x1234567a00000000ull);
    register U fixed asm("edi") = 34;
    asm volatile ("addl $8, %%edi" : "+r"(fixed) : : "cc");
    CHECK(fixed == 42);
    return 0;
}
