int increment(int);
int combine(int);

int main(void) {
    if (increment(7) != 8)
        return 1;
    return combine(6) != 42;
}
