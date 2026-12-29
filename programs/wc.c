/* wc [file...]: how many lines, words and bytes are in the files, or in what is typed. */
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

struct counts {
    unsigned long lines, words, bytes;
};

static void show(const struct counts *n, const char *name)
{
    printf("%7lu %7lu %7lu%s%s\n", n->lines, n->words, n->bytes, *name ? " " : "", name);
}

/* Closes f, which is NULL if it could not be opened. Returns 0, or 1 if it cannot be read. */
static int count(FILE *f, const char *name, struct counts *total)
{
    struct counts n = { 0, 0, 0 };
    int c, before = ' ';
    if (!f) {
        fprintf(stderr, "wc: %s: %s\n", name, strerror(errno));
        return 1;
    }
    for (; (c = getc(f)) != EOF; before = c) {
        n.lines += c == '\n';
        n.words += isspace(before) && !isspace(c);
        n.bytes++;
    }
    int failed = ferror(f);
    if (failed)
        fprintf(stderr, "wc: %s: %s\n", *name ? name : "input", strerror(errno));
    else
        show(&n, name);
    fclose(f);
    total->lines += n.lines;
    total->words += n.words;
    total->bytes += n.bytes;
    return failed;
}

int main(int argc, char **argv)
{
    struct counts total = { 0, 0, 0 };
    int failed = 0;
    if (argc < 2)
        return count(stdin, "", &total);
    for (int i = 1; i < argc; i++)
        failed |= count(fopen(argv[i], "r"), argv[i], &total);
    if (argc > 2)
        show(&total, "total");
    return failed;
}
