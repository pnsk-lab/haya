/* Compiled by the system compiler with -fcommon and split sections. */
extern int slots[], bias;
int shared;
int values[] = {19, 23};
static int private_value;
static const int *const table[] = {values, values + 1};

__attribute__((constructor)) static void initialize(void) {
    private_value = 13;
}

int lookup(int index) {
    return *table[index] + bias + private_value + slots[0] + shared;
}
