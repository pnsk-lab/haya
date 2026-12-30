extern int values[], shared, lookup(int);

_Alignas(64) int slots[8] = {0};
int bias = 7;
int *second = values + 1;
int (*callback)(int) = lookup;
static int private_value = 5;

int main(void) {
    if ((unsigned long)slots % 64 || slots[0] || shared)
        return 1;
    if (second != &values[1] || *second != 23)
        return 2;
    if (callback != lookup || callback(1) != 23 + 7 + 13)
        return 3;
    slots[0] = private_value;
    shared = 2;
    if (lookup(0) != 19 + 7 + 13 + 5 + 2)
        return 4;
    return 0;
}
