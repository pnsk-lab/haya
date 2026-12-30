int external = 7;
int adjust(int x, int y, int z) {
    return 100 * x + 10 * y + z + external;
}
__attribute__((visibility("hidden"))) int hidden(int n) {
    return n + external;
}
