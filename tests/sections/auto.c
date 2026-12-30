int ordinary = 12;
int empty;
const int frozen = 77;
const int matrix[][2] = {{1, 2}, {3, 4}};
const int (*row)[2] = matrix;
const int zero;
_Thread_local int current = 5;
_Thread_local int spare;

static int f(void) { return 4; }
extern int alias(void) __attribute__((alias("f")));
int __attribute__((section(".explicit"))) add(int i) { return i + ordinary; }
int throwaway(void) { return 8; }

int main(void) {
    if (empty || zero || spare || current != 5 || alias() != 4 || add(6) != 18)
        return 2;
    row++;
    return frozen != 77 || (*row)[1] != 4;
}
