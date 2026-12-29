/* sort [-o result] [file...]: the lines of the files, or of what is typed, in the order of their
 * bytes. The result can be one of the files, because it is written after all of them are read. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PART 4096                               /* each read has room for at least this */

struct line {
    const char *text;
    size_t len;                                 /* without the '\n' */
};

static char *text;
static size_t len, room, lines;

static _Noreturn void fail(const char *name)
{
    fprintf(stderr, "sort: %s: %s\n", name, strerror(errno));
    exit(1);
}

static void add(FILE *f, const char *name)
{
    size_t n;
    if (!f)
        fail(name);
    do {
        if (room - len < PART) {
            room = room ? 2 * room : 2 * PART;
            text = realloc(text, room);
            if (!text)
                fail(name);
        }
        n = fread(text + len, 1, room - len, f);
        len += n;
    } while (n);
    if (ferror(f))
        fail(name);
    fclose(f);
    if (len && text[len - 1] != '\n')           /* the last line of a file may have no end */
        text[len++] = '\n';
}

static int compare(const void *a, const void *b)
{
    const struct line *x = a, *y = b;
    int order = memcmp(x->text, y->text, x->len < y->len ? x->len : y->len);
    return order ? order : (x->len > y->len) - (x->len < y->len);
}

int main(int argc, char **argv)
{
    const char *result = NULL;
    int first = 1;
    if (argc > 1 && strcmp(argv[1], "-o") == 0) {
        if (argc == 2) {
            fprintf(stderr, "Usage: sort [-o result] [file...]\n");
            return 1;
        }
        result = argv[2];
        first = 3;
    }
    if (first == argc)
        add(stdin, "input");
    for (int i = first; i < argc; i++)
        add(fopen(argv[i], "r"), argv[i]);

    for (size_t i = 0; i < len; i++)
        lines += text[i] == '\n';
    struct line *all = calloc(lines, sizeof(*all));
    if (!all)
        fail("list of lines");
    const char *at = text;
    for (size_t i = 0; i < lines; i++) {
        const char *end = memchr(at, '\n', (size_t)(text + len - at));
        all[i] = (struct line){ at, (size_t)(end - at) };
        at = end + 1;
    }
    qsort(all, lines, sizeof(*all), compare);

    FILE *out = result ? fopen(result, "w") : stdout;
    if (!out)
        fail(result);
    for (size_t i = 0; i < lines; i++)
        fwrite(all[i].text, 1, all[i].len + 1, out);
    int failed = ferror(out);
    if (fclose(out) || failed)                  /* a full disk may show only now */
        fail(result ? result : "output");
    return 0;
}
