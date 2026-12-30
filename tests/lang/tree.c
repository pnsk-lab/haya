#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

typedef struct Tree {
    int key;
    struct Tree *child[2];
} Tree;

static void insert(Tree **link, Tree *node)
{
    while (*link)
        link = &(*link)->child[node->key > (*link)->key];
    *link = node;
}

static int *walk(const Tree *node, int *out)
{
    if (!node) return out;
    out = walk(node->child[0], out);
    *out++ = node->key;
    return walk(node->child[1], out);
}

int main(void)
{
    enum { N = 31 };
    Tree *root = 0, pool[N] = { 0 };
    int result[N];
    for (int i = 0; i < N; ++i) {
        pool[i].key = (i * 19 + 6) % N;
        insert(&root, pool + i);
    }
    CHECK(root == pool && root->key == 6);
    CHECK(walk(root, result) == result + N);
    for (int i = 0; i < N; ++i) CHECK(result[i] == i);
    return 0;
}
