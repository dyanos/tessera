#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

typedef struct { double *data; int64_t offset, length, stride; } View;
typedef double Kernel(View *, View *);
extern Kernel dot_auto, dot_material, dot_fused;
static size_t bytes;
void *track(size_t n) {
    bytes += n;
    return malloc(n);
}

int main(void) {
    Kernel *plans[] = {dot_fused, dot_material, dot_auto};
    const char *names[] = {"fused", "material", "auto"};
    LARGE_INTEGER freq, a, b, c;
    QueryPerformanceFrequency(&freq);
    double terms[] = {1e20, 1.0, -1e20, 2.0};
    double ones[] = {1, 1, 1, 1};
    View ordered = {terms, 0, 4, 1}, unit = {ones, 0, 4, 1};
    unsigned selected = 0;
    puts("n stride mode selected first_us repeat_us bytes_per_call");
    for (int s = 1; s <= 512; s *= 8) {
        for (int n = 256; n <= (s == 512 ? 4096 : 65536); n *= (s == 512 ? 16 : 256)) {
            double *x = malloc(sizeof(double) * n * s * 2);
            if (!x) return 1;
            for (int i = 0; i < n * s * 2; i++) x[i] = (i % 23 - 11) / 7.0;
            View left = {x, 0, n, s}, right = {x + n * s, s - 1, n, s};
            double reference = 0;
            int reps = (s >= 64 ? 2097152 : 8388608) / n;
            for (int p = 0; p < 3; p++) {
                bytes = 0;
                QueryPerformanceCounter(&a);
                double first = plans[p](&left, &right);
                QueryPerformanceCounter(&b);
                double last = first;
                for (int k = 0; k < reps; k++) last = plans[p](&left, &right);
                QueryPerformanceCounter(&c);
                if (!p) reference = first;
                if (memcmp(&first, &reference, 8) || memcmp(&last, &reference, 8)) return 2;
                size_t used = bytes / (reps + 1);
                if ((p == 0 && used) || (p == 1 && used != 8 * n)) return 3;
                if (p == 2) selected |= used ? 2 : 1;
                printf("%d %d %s %s %.3f %.3f %zu\n", n, s, names[p], used ? "material" : "fused",
                       (b.QuadPart-a.QuadPart)*1e6/freq.QuadPart,
                       (c.QuadPart-b.QuadPart)*1e6/freq.QuadPart/reps, used);
            }
            free(x);
        }
    }
    for (int p = 0; p < 3; p++) {
        if (plans[p](&ordered, &unit) != 2.0) return 4;
    }
    return selected == 3 ? 0 : 5;
}

