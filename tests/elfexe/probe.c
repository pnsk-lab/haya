/* Two implementations sharing one exported name. The default version uses
   both a writable data symbol and a function supplied by the executable. */
extern int callback(int);

int original = 40;
extern int shared_state __attribute__((weak, alias("original")));
int elements[] = {1, 2, 3};
int *state_address(void) { return &original; }
int legacy(int n) { return -n; }
int current(int n) { return callback(original + n); }

__asm__(".symver legacy,probe@PROBE_1");
__asm__(".symver current,probe@@PROBE_2");
