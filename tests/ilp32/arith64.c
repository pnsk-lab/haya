/* 64-bit arithmetic must be inline; freestanding i386 output has no libgcc. */
long long sdiv64(long long a, long long b) { return a / b; }
long long srem64(long long a, long long b) { return a % b; }
unsigned long long udiv64(unsigned long long a, unsigned long long b) { return a / b; }
unsigned long long urem64(unsigned long long a, unsigned long long b) { return a % b; }
long long shl64(long long a, int n) { return a << n; }
long long sar64(long long a, int n) { return a >> n; }
unsigned long long shr64(unsigned long long a, int n) { return a >> n; }
long long mul64(long long a, long long b) { return a * b; }
