/* A direct call to a strong stub can be folded under the static kernel
   code model. Argument side effects and interposable calls must survive. */
struct device { int ready; };
static int calls;
_Bool available(const struct device *d) { return 0 && d && d->ready; }
extern void unavailable(void);

int check(struct device *d)
{
    if (available((++calls, d))) unavailable();
    return calls;
}

__attribute__((weak)) int fallback(void) { return 0; }
__attribute__((noinline)) int preserved(void) { return 7; }

int main(void)
{
    struct device d = {1};
    return check(&d) != 1 || check(0) != 2 || fallback() != 42 || preserved() != 7;
}
