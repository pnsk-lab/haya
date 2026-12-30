/* The declaration shapes also occur in the Linux EFI stub. */
#define FW __attribute__((ms_abi))
typedef unsigned long Status;
typedef Status (*Native)(long, long, long, long, long);
typedef Status Allocate(unsigned, unsigned, unsigned long, unsigned long *, unsigned);
typedef struct {
    Allocate FW *allocate;
    Status __attribute__((__noreturn__)) (FW *exit)(void *, Status);
} Table;
typedef unsigned long (FW *Entry)(Table *, Native);
extern Status FW entry(Table *, Native);

#ifdef ABI_CALLER
static Status native(long a, long b, long c, long d, long e) {
    return a + b + c + d + e;
}
static Status FW allocate(unsigned kind, unsigned type, unsigned long count, unsigned long *mem,
                          unsigned flags) {
    *mem = 0x1234567800000000ul + count;
    return kind + type + flags;
}
static Table ops = { allocate, 0 };
static Entry volatile callback = entry;
int main(void) {
    return callback(&ops, native) != 0x1234567800000024ul;
}
#else
Status FW entry(Table *ops, Native callback) {
    unsigned long result;
    Status rc = ops->allocate(1, 2, 7, &result, 11);
    return result + rc + callback(1, 2, 3, 4, 5);
}
#endif
