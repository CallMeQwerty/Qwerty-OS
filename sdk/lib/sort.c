#include <stdlib.h>

typedef int (*compare_fn)(const void *, const void *);

static void swap(char *a, char *b, size_t size)
{
    for (; size; size--, a++, b++) {
        char c = *a;
        *a = *b;
        *b = c;
    }
}

/* Lets element i sink until none of the two below it is larger. */
static void sink(char *base, size_t i, size_t count, size_t size, compare_fn compare)
{
    for (size_t child; i < count / 2; i = child) {
        child = 2 * i + 1;
        if (child + 1 < count && compare(base + child * size, base + (child + 1) * size) < 0)
            child++;
        if (compare(base + i * size, base + child * size) >= 0)
            return;
        swap(base + i * size, base + child * size, size);
    }
}

/* A heapsort: it needs no memory and does not call itself, and no order of the elements makes it
 * slow. */
void qsort(void *base, size_t count, size_t size, compare_fn compare)
{
    for (size_t i = count / 2; i; i--)
        sink(base, i - 1, count, size, compare);
    for (; count > 1; count--) {
        swap(base, (char *)base + (count - 1) * size, size);
        sink(base, 0, count - 1, size, compare);
    }
}

void *bsearch(const void *key, const void *base, size_t count, size_t size, compare_fn compare)
{
    const char *from = base;
    while (count) {
        const char *middle = from + count / 2 * size;
        int order = compare(key, middle);
        if (order == 0)
            return (void *)middle;
        if (order > 0) {
            from = middle + size;
            count--;
        }
        count /= 2;
    }
    return NULL;
}
