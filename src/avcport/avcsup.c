/* The two C-library calls libavc makes that the module does not have. */
#include "avcsup.h"
int snprintf(char *s, size_t n, const char *fmt, ...) { if (n) s[0] = 0; return 0; }
void qsort(void *base, size_t n, size_t sz, int (*cmp)(const void *, const void *))
{
    unsigned char *b = base, tmp[64];
    if (sz > sizeof tmp) return;
    for (size_t i = 1; i < n; ++i) {            /* insertion sort: the lists sorted here hold at most 16 reference pictures */
        size_t j = i;
        for (size_t k = 0; k < sz; ++k) tmp[k] = b[i * sz + k];
        while (j > 0 && cmp(b + (j - 1) * sz, tmp) > 0) { for (size_t k = 0; k < sz; ++k) b[j * sz + k] = b[(j - 1) * sz + k]; --j; }
        for (size_t k = 0; k < sz; ++k) b[j * sz + k] = tmp[k];
    }
}
size_t strnlen(const char *s, size_t n) { size_t i = 0; while (i < n && s[i]) ++i; return i; }
