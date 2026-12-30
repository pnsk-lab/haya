extern int shared_state, *state_address(void), probe(int);
extern int elements[];
static int (*fn)(int) = probe;
static int *last = elements + 2;

int callback(int n) { return n + 1; }

int main(void) {
    if (fn != &probe || fn(1) != 42) return 1;
    if (state_address() != &shared_state || shared_state != 40) return 2;
    shared_state++;
    if (*state_address() != 41 || probe(1) != 43) return 3;
    if (*last != 3) return 4;
    return 0;
}
