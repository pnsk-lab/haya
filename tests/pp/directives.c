#
     # /* An empty preprocessing directive. */
#define GP 8
#define GP /* same replacement list */ 8
#define SYMBOL GP
#define IGNORE
#define EMPTY()
#define THREE /**/ (3)
#define READ() SYMBOL
#define FUNCTION(x) (x)
#define FUNCTION(x) (x)

int main(void)
{
    if (IGNORE GP EMPTY() != 8) return 1;
    if (READ() != 8 || THREE != 3) return 2;
    if (FUNCTION(10) != 10) return 3;
    #undef GP
    #undef GP
    #ifdef GP
    #error GP should be absent
    #else
    #define GP 19
    #endif
    if (READ() != 19 || SYMBOL != 19) return 4;
    #undef FUNCTION
    #define FUNCTION (GP + 5)
    if (FUNCTION != 24) return 5;
    #ifndef IGNORE
    #error An empty replacement list still defines a macro
    #endif
    return 0;
}
