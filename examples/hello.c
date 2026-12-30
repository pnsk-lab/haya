#include <stdio.h>

int main(int argc, char **argv) {
    const char *name = argc > 1 ? argv[1] : "世界";
    printf("こんにちは、%s！\n", name);
    return 0;
}
