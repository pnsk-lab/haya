/* Read whitespace-separated numbers until EOF. Welford's recurrence
   avoids subtracting two large nearly equal sums to obtain the variance. */
#include <math.h>
#include <stdio.h>

int main(void) {
    size_t n = 0;
    double x, mean = 0, m2 = 0;
    while (scanf("%lf", &x) == 1) {
        if (!isfinite(x)) {
            fputs("expected only finite numbers\n", stderr);
            return 1;
        }
        double delta = x - mean;
        mean += delta / ++n;
        m2 += delta * (x - mean);
    }
    if (ferror(stdin) || !feof(stdin) || !n) {
        fputs("expected a nonempty list of numbers\n", stderr);
        return 1;
    }
    if (!isfinite(m2) || !isfinite(mean)) {
        fputs("input range too large\n", stderr);
        return 1;
    }
    printf("n=%zu mean=%.6f stddev=%.6f\n", n, mean, sqrt(m2 / n));
    return 0;
}
