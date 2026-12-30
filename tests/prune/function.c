/* Function designators and &function denote the same non-null value.
   Linker-supplied names and integer-truncated addresses need actual tests. */
typedef int (*Callback)(int);
static int target(int x) __attribute__((aligned(256)));
static int target(int x) { return x + 7; }
extern int maybe(int) __attribute__((weak));
extern int linker_zero(int);
extern void must_disappear(void);

int main(void) {
    if (target == ((void *)0) || 0 == &target || !target || !(_Bool)&target)
        must_disappear();
    if (!(target != 0) || !(0 != &target))
        must_disappear();
    if (target) {} else must_disappear();
    if (!(target ? 1 : 0))
        must_disappear();
    int calls = 0;
    if (!(target && ++calls) || !(&target || ++calls) || calls != 1)
        return 1;
    Callback volatile p = target;
    if (!p || p(13) != 20 || p != target)
        return 2;
    p = 0;
    if (p || maybe || &linker_zero != 0 || (_Bool)linker_zero)
        return 3;
    if ((unsigned char)(unsigned long)target)
        return 4;
    return 0;
}
