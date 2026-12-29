/* Tests stdio for programs, sdk/lib/stdio.c, with a simulated kernel that has files in memory. The
 * same random calls go to the stdio of this computer, with real files, and must give the same
 * results and the same files. libc_names.h gives our functions other names, such as q_fopen. */
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

typedef struct __file QFILE;
extern QFILE *__stdin, *__stdout, *__stderr;
extern int q_errno;
int (*__flush_files)(void);                     /* exit calls it */
QFILE *q_fopen(const char *, const char *);
int q_fclose(QFILE *), q_fflush(QFILE *);
int q_fgetc(QFILE *), q_getc(QFILE *), q_getchar(void), q_ungetc(int, QFILE *);
char *q_fgets(char *, int, QFILE *);
size_t q_fread(void *, size_t, size_t, QFILE *);
int q_fputc(int, QFILE *), q_putc(int, QFILE *), q_putchar(int);
int q_fputs(const char *, QFILE *), q_puts(const char *);
size_t q_fwrite(const void *, size_t, size_t, QFILE *);
int q_printf(const char *, ...), q_fprintf(QFILE *, const char *, ...);
int q_sprintf(char *, const char *, ...), q_snprintf(char *, size_t, const char *, ...);
int q_fseek(QFILE *, long, int);
long q_ftell(QFILE *);
void q_rewind(QFILE *), q_clearerr(QFILE *);
int q_feof(QFILE *), q_ferror(QFILE *);
int q_remove(const char *), q_rename(const char *, const char *);
void q_perror(const char *);
void *q_malloc(size_t), q_free(void *);

#define CHECK(ok, ...) do { \
        if (!(ok)) { \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #ok); \
            printf(__VA_ARGS__); \
            printf("\n"); \
            exit(1); \
        } \
    } while (0)

/* Always the same numbers, so that a failure comes again. */
static uint32_t rnd(uint32_t below)
{
    static uint32_t x = 0x51574552;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x % below;
}

/* ---------- the kernel ---------- */

/* From include/qwerty/abi.h. Our errno has the same numbers, without the minus. */
enum { READ = 1, WRITE = 2, CREATE = 4, EXCLUSIVE = 8, TRUNCATE = 16, APPEND = 32 };
enum { NOT_FOUND = -1, EXISTS = -2, IS_DIR = -4, INVALID = -12, BAD_HANDLE = -13, ACCESS = -14,
       NO_MEMORY = -18, NO_SPACE = -19, IO = -21 };

#define FILES   4
#define HANDLES 10
#define SIZE    300000

static struct { char name[20]; unsigned char data[SIZE]; uint32_t size; int is_dir; } files[FILES];
static struct { int file, flags; int64_t at; } handles[HANDLES] = {  /* file: from 1 */
    { 0, READ, 0 }, { 0, WRITE, 0 }, { 0, WRITE, 0 },
};
static uint32_t disk_size = UINT32_MAX;         /* a write past it finds no room */
static int in_parts = 1;                    /* some calls do only a part */
static int read_error;                          /* what the next SYS_READ returns, if not 0 */
static int close_error, console_error;          /* and all SYS_CLOSE and SYS_WRITE of the console */
static int console = 1;                         /* or the first three are files */

/* What the program has written to the console, each call with the handle in front of it. */
static char screen[20000];
static const char *typed = "";                  /* what SYS_READ gives, a line at a time */

static int find(const char *name)
{
    for (int i = 0; i < FILES; i++)
        if (strcmp(files[i].name, name) == 0)
            return i + 1;
    return 0;
}

static int open_handle(int h)
{
    return h >= 3 && h < HANDLES && handles[h].file;
}

int sys_open(const char *path, int flags)
{
    int file = find(path), h = 3;
    if (file && (flags & EXCLUSIVE))
        return EXISTS;
    if (!file && !(flags & CREATE))
        return NOT_FOUND;
    if (!file) {
        file = find("");
        CHECK(file, "too many files");
        strcpy(files[file - 1].name, path);
        files[file - 1].size = 0;
    }
    if (flags & TRUNCATE)
        files[file - 1].size = 0;
    while (handles[h].file)
        CHECK(++h < HANDLES, "too many handles");
    handles[h].file = file;
    handles[h].flags = flags;
    handles[h].at = 0;
    return h;
}

int sys_close(int h)
{
    if (!open_handle(h))
        return h >= 0 && h < 3 ? 0 : BAD_HANDLE;
    handles[h].file = 0;
    return close_error;
}

int32_t sys_read(int h, void *buf, uint32_t len)
{
    CHECK(len > 0, "a read of nothing");
    if (read_error) {
        int error = read_error;
        read_error = 0;
        return error;
    }
    if (h == 0) {
        strcat(screen, "[read]");
        uint32_t line = (uint32_t)strcspn(typed, "\n");
        line += typed[line] == '\n';
        if (line > len)
            line = len;
        memcpy(buf, typed, line);
        typed += line;
        return (int32_t)line;
    }
    if (!open_handle(h) || !(handles[h].flags & READ))
        return open_handle(h) ? ACCESS : BAD_HANDLE;
    int f = handles[h].file - 1;
    int64_t left = files[f].size - handles[h].at;
    if (left <= 0)
        return 0;
    if (len > left)
        len = (uint32_t)left;
    if (in_parts && rnd(3) == 0)
        len = 1 + rnd(len);
    memcpy(buf, files[f].data + handles[h].at, len);
    handles[h].at += len;
    return (int32_t)len;
}

int32_t sys_write(int h, const void *buf, uint32_t len)
{
    CHECK(len > 0, "a write of nothing");
    if (h == 1 || h == 2) {
        if (console_error)
            return console_error;
        size_t used = strlen(screen);
        CHECK(used + len + 4 < sizeof(screen), "the screen is full");
        if (in_parts && rnd(3) == 0)
            len = 1 + rnd(len);
        sprintf(screen + used, h == 1 ? "%.*s" : "{%.*s}", (int)len, (const char *)buf);
        return (int32_t)len;
    }
    if (!open_handle(h) || !(handles[h].flags & WRITE))
        return open_handle(h) ? ACCESS : BAD_HANDLE;
    int f = handles[h].file - 1;
    if (handles[h].flags & APPEND)
        handles[h].at = files[f].size;
    if (in_parts && rnd(3) == 0)
        len = 1 + rnd(len);
    if (handles[h].at + len > disk_size) {
        if (handles[h].at >= disk_size)
            return NO_SPACE;
        len = disk_size - (uint32_t)handles[h].at;
    }
    CHECK(handles[h].at + len <= SIZE, "a file is too large");
    if (handles[h].at > files[f].size)
        memset(files[f].data + files[f].size, 0, (size_t)handles[h].at - files[f].size);
    memcpy(files[f].data + handles[h].at, buf, len);
    handles[h].at += len;
    if (handles[h].at > files[f].size)
        files[f].size = (uint32_t)handles[h].at;
    return (int32_t)len;
}

int sys_seek(int h, int64_t *offset, int whence)
{
    if (!open_handle(h))
        return INVALID;
    int64_t to = *offset + (whence == 0 ? 0 : whence == 1 ? handles[h].at
                                                          : files[handles[h].file - 1].size);
    if (to < 0 || whence < 0 || whence > 2)
        return INVALID;
    *offset = handles[h].at = to;
    return 0;
}

int sys_fstat(int h, uint32_t *st)
{
    CHECK(h >= 0 && h < 3, "fstat of %d", h);
    st[0] = console ? 2 : 0;
    return 0;
}

int sys_unlink(const char *path)
{
    int file = find(path);
    if (!file || files[file - 1].is_dir)
        return file ? IS_DIR : NOT_FOUND;
    files[file - 1].name[0] = '\0';
    return 0;
}

int sys_rmdir(const char *path)
{
    int file = find(path);
    CHECK(file && files[file - 1].is_dir, "rmdir of %s", path);
    files[file - 1].name[0] = '\0';
    files[file - 1].is_dir = 0;
    return 0;
}

int sys_rename(const char *from, const char *to)
{
    if (!find(from) || find(to))
        return find(to) ? EXISTS : NOT_FOUND;
    strcpy(files[find(from) - 1].name, to);
    return 0;
}

/* Memory for fopen comes from here. */
static int maps, no_memory;

int sys_map(uint32_t size, void **address)
{
    if (no_memory)
        return NO_MEMORY;
    maps++;
    return posix_memalign(address, 4096, size) ? NO_MEMORY : 0;
}

int sys_unmap(void *address, uint32_t size)
{
    (void)size;
    free(address);
    return 0;
}

_Noreturn void q_abort(void)
{
    CHECK(0, "%s", screen);
    exit(1);
}

/* ---------- next to the stdio of this computer ---------- */

static char path[64];                           /* of the real file */
static QFILE *ours;
static FILE *theirs;
static const char *mode;
static int calls;
static int pushed;                              /* a character from ungetc waits */

static long long result;                        /* of the last call */

#define SAME(our_call, their_call) do { \
        long long our_result = our_call, their_result = their_call; \
        calls++; \
        CHECK(our_result == their_result, "call %d in mode %s: %lld, not %lld", calls, mode, \
              our_result, their_result); \
        result = our_result; \
    } while (0)

static void open_both(const char *new_mode)
{
    mode = new_mode;
    ours = q_fopen("file", mode);
    theirs = fopen(path, mode);
    CHECK(!ours == !theirs, "mode %s: %p, %p", mode, (void *)ours, (void *)theirs);
}

static void close_both(void)
{
    static unsigned char real[SIZE];
    SAME(q_fclose(ours), fclose(theirs));
    int f = find("file") - 1;
    FILE *check = fopen(path, "rb");
    size_t size = fread(real, 1, SIZE, check);
    fclose(check);
    CHECK(size == files[f].size, "%u bytes, not %zu, after mode %s", files[f].size, size, mode);
    CHECK(memcmp(real, files[f].data, size) == 0, "other bytes in the file, after mode %s", mode);
}

static void random_text(char *to, size_t len)
{
    for (size_t i = 0; i < len; i++)
        to[i] = (char)(rnd(20) ? 'a' + rnd(26) : '\n');
    to[len] = '\0';
}

static void random_write(void)
{
    static char text[10001];
    size_t len = rnd(10) ? rnd(60) : rnd(10000), size = 1 + rnd(8);
    random_text(text, len);
    switch (rnd(5)) {
    case 0:
        SAME(q_fputc(text[0], ours), fputc(text[0], theirs));
        break;
    case 1:
        SAME(q_fputs(text, ours) < 0, fputs(text, theirs) < 0);
        break;
    case 2:
        SAME(q_fwrite(text, size, len / size, ours), fwrite(text, size, len / size, theirs));
        break;
    case 3:
        SAME(q_fprintf(ours, "%s|%-9d|%#lx", text, 77, 1234567890123L),
             fprintf(theirs, "%s|%-9d|%#lx", text, 77, 1234567890123L));
        break;
    case 4:
        SAME(q_putc(200, ours), putc(200, theirs));
    }
}

static void random_read(void)
{
    static char a[10001], b[10001];
    int len = rnd(10) ? (int)rnd(80) : (int)rnd(10000), size = 1 + (int)rnd(8), c;
    memset(a, '~', sizeof(a));
    memset(b, '~', sizeof(b));
    switch (rnd(4)) {
    case 0:
        SAME(q_fgetc(ours), getc(theirs));
        pushed = pushed && result == EOF;
        break;
    case 1:
        SAME(q_getc(ours), fgetc(theirs));
        pushed = pushed && result == EOF;
        if (result != EOF && rnd(2)) {
            c = rnd(2) ? (int)result : 'Z';
            SAME(q_ungetc(c, ours), ungetc(c, theirs));
            pushed = 1;
        }
        break;
    case 2:
        SAME(q_fgets(a, len + 1, ours) == a, fgets(b, len + 1, theirs) == b);
        pushed = pushed && !(result && a[0]);
        break;
    case 3:
        SAME(q_fread(a, (size_t)size, (size_t)(len / size), ours),
             fread(b, (size_t)size, (size_t)(len / size), theirs));
        pushed = pushed && !result;
    }
    CHECK(memcmp(a, b, sizeof(a)) == 0, "call %d in mode %s: read %.40s, not %.40s", calls, mode,
          a, b);
}

/* C allows a read after a write, and the other way round, only with an fseek or fflush between. */
static void random_calls(int count)
{
    enum { NOTHING, WROTE, HAS_READ } last = NOTHING;
    pushed = 0;
    for (int i = 0; i < count; i++) {
        uint32_t what = rnd(10);
        if (what < 4 && last != HAS_READ) {
            random_write();
            last = WROTE;
        } else if (what < 8 && last != WROTE) {
            random_read();
            last = HAS_READ;
        } else if (what == 8 && !pushed) {
            int whence = (int)rnd(3);
            long offset = whence == 0 ? (long)rnd(12000) : (long)rnd(6000) - 5000;
            if (rnd(4) == 0)
                q_rewind(ours), rewind(theirs);
            else
                SAME(q_fseek(ours, offset, whence), fseek(theirs, offset, whence));
            last = NOTHING;
        } else if (what == 9) {
            if (last != HAS_READ)
                SAME(q_fflush(ours), fflush(theirs));
            if (last == WROTE)
                last = NOTHING;
        }
        if (!pushed && rnd(2))
            SAME(q_ftell(ours), ftell(theirs));
        SAME(q_feof(ours), feof(theirs) != 0);
        SAME(q_ferror(ours), ferror(theirs) != 0);
        if (rnd(50) == 0)
            q_clearerr(ours), clearerr(theirs);
    }
}

static void test_random(void)
{
    static const char *const modes[] = { "r", "w", "a", "r+", "w+", "a+", "rb+", "ab", "w+b" };
    for (int i = 0; i < 3000; i++) {
        /* Not at once back to an empty file. */
        const char *next = modes[rnd(9)];
        if (next[0] == 'w' && rnd(4))
            next = "r+";
        if (find("file") && files[find("file") - 1].size > SIZE / 2)
            next = "w+";
        open_both(next);
        if (!ours)
            continue;
        random_calls(1 + (int)rnd(40));
        close_both();
    }
    CHECK(maps < 5, "fclose does not give the memory back: %d calls", maps);
}

/* ---------- the console ---------- */

#define SCREEN(text) do { \
        CHECK(strcmp(screen, text) == 0, "the console has \"%s\"", screen); \
        screen[0] = '\0'; \
    } while (0)

static void test_console(void)
{
    /* Each line when it ends, and what is behind it with the next one or with fflush. A call gives
     * all its lines to the kernel together. */
    q_printf("one");
    SCREEN("");
    q_printf(" line\nand %d", 2);
    SCREEN("one line\nand 2");
    q_putchar('.');
    SCREEN("");
    CHECK(q_puts("") == 0, "puts");
    SCREEN(".\n");
    q_fputs("rest", __stdout);
    CHECK(q_fflush(__stdout) == 0, "fflush");
    SCREEN("rest");
    CHECK(q_fflush(NULL) == 0, "fflush");
    SCREEN("");

    /* stderr at the end of each call, and the whole call at once. */
    in_parts = 0;
    q_fprintf(__stderr, "%d%%", 50);
    SCREEN("{50%}");
    q_fputc('!', __stderr);
    SCREEN("{!}");
    q_errno = -NOT_FOUND;
    q_perror("file");
    q_errno = -NOT_FOUND;
    q_perror("");
    SCREEN("{file: no such file or directory\n}{no such file or directory\n}");
    in_parts = 1;

    console_error = IO;
    CHECK(q_fprintf(__stderr, "x") == -1 && q_errno == -IO && q_ferror(__stderr), "fprintf");
    CHECK(q_fputs("x", __stderr) == EOF && q_puts("x") == EOF && q_ferror(__stdout), "puts");
    console_error = 0;
    CHECK(q_fputs("x", __stderr) >= 0, "after an error");
    SCREEN("{x}");

    /* A question is there before the answer is read, but not again while there are answers. */
    typed = "Jan 12\nx\nlast";
    char line[20];
    q_printf("Name? ");
    CHECK(q_fgets(line, 5, __stdin) == line && strcmp(line, "Jan ") == 0, "%s", line);
    SCREEN("Name? [read]");
    q_printf("Age? ");
    CHECK(q_getchar() == '1' && q_fgets(line, 20, __stdin) && strcmp(line, "2\n") == 0, "%s", line);
    SCREEN("");
    CHECK(q_getchar() == 'x' && q_getchar() == '\n', "a line");
    SCREEN("Age? [read]");
    CHECK(q_fgets(line, 20, __stdin) && strcmp(line, "last") == 0, "%s", line);
    CHECK(q_feof(__stdin) && !q_ferror(__stdin) && q_getchar() == EOF, "the end");
    SCREEN("[read][read]");                     /* and not a third time after the end */
    typed = "more\n";
    q_clearerr(__stdin);
    CHECK(!q_feof(__stdin) && q_getchar() == 'm', "after clearerr");
    screen[0] = '\0';
    CHECK(q_fseek(__stdin, 0, SEEK_SET) == -1 && q_errno == -INVALID, "fseek: %d", q_errno);
    CHECK(q_ftell(__stdout) == -1, "ftell");
    CHECK(q_getchar() == 'o', "a failed fseek loses what was read");

    /* exit writes what is left, and the first three go away like all others. */
    q_printf("bye");
    CHECK(__flush_files && __flush_files() == 0, "the end of the program");
    SCREEN("bye");
    q_printf("last");
    CHECK(q_fclose(__stdout) == 0 && q_printf("x\n") == -1 && q_errno == -ACCESS, "%d", q_errno);
    SCREEN("last");
}

/* If the first three lead to files, lines are nothing special, and a read writes nothing. In a
 * process of its own, because stdio looks only once whether they are the console. */
static void test_redirected(void)
{
    fflush(stdout);
    pid_t child = fork();
    if (child == 0) {
        console = 0;
        typed = "x";
        CHECK(q_puts("line") == 0 && q_getchar() == 'x', "puts");
        SCREEN("[read]");
        q_fflush(__stdout);
        SCREEN("line\n");
        exit(0);
    }
    int status = 1;
    CHECK(child > 0 && waitpid(child, &status, 0) == child && status == 0, "status %d", status);
}

/* ---------- errors ---------- */

static void set_file(const char *text)
{
    QFILE *f = q_fopen("file", "w");
    CHECK(f && q_fputs(text, f) >= 0 && q_fclose(f) == 0, "%d", q_errno);
}

static void test_errors(void)
{
    static const char *const wrong[] = { "", "q", "+r", "rx", "rw", "r+x", "w+ ", "R" };
    enum { BUFFER = 4096 };                     /* our BUFSIZ */
    static char large[2 * BUFFER + 1];
    char text[20];
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
        q_errno = 0;
        CHECK(!q_fopen("file", wrong[i]) && q_errno == -INVALID, "mode %s: %d", wrong[i], q_errno);
    }
    set_file("text");
    CHECK(!q_fopen("nothing", "r") && q_errno == -NOT_FOUND, "%d", q_errno);
    CHECK(!q_fopen("nothing", "r+") && q_errno == -NOT_FOUND, "%d", q_errno);
    CHECK(!q_fopen("file", "wx") && q_errno == -EXISTS, "%d", q_errno);
    CHECK(files[find("file") - 1].size == 4, "wx has emptied the file");

    /* Handles and memory come back, also after errors. */
    int before = maps;
    for (int i = 0; i < 1000; i++) {
        QFILE *f = q_fopen("file", "ab+");
        CHECK(f, "%d", q_errno);
        close_error = i % 2 ? IO : 0;
        CHECK(q_fclose(f) == (i % 2 ? EOF : 0), "fclose");
        CHECK(!q_fopen("nothing", "r"), "nothing");
    }
    close_error = 0;
    CHECK(maps - before < 3, "%d areas of memory", maps - before);

    /* The wrong direction. */
    QFILE *f = q_fopen("file", "r");
    CHECK(q_fputc('x', f) == EOF && q_errno == -ACCESS && q_ferror(f) && !q_feof(f), "fputc");
    CHECK(q_fgetc(f) == 't', "a read after it");
    q_clearerr(f);
    CHECK(!q_ferror(f) && q_fprintf(f, "x") == -1 && q_ferror(f), "fprintf");
    q_rewind(f);
    CHECK(!q_ferror(f), "rewind keeps the error");

    /* A read that fails is an error and not the end, and can be tried again. */
    read_error = IO;
    CHECK(q_fread(text, 1, 4, f) == 0 && q_errno == -IO && q_ferror(f) && !q_feof(f), "fread");
    CHECK(q_fgets(text, 20, f) == text && strcmp(text, "text") == 0, "fgets");
    q_rewind(f);
    CHECK(q_fgetc(f) == 't', "fgetc");
    CHECK(q_ungetc(EOF, f) == EOF && q_fgetc(f) == 'e', "ungetc of EOF");
    CHECK(q_ungetc(0xFF, f) == 0xFF && q_fgetc(f) == 0xFF, "a character like EOF");
    CHECK(q_fread(text, SIZE_MAX / 2 + 1, 2, f) == 0 && q_feof(f), "fread of too much");
    CHECK(q_ungetc('y', f) == 'y' && !q_feof(f) && q_fgetc(f) == 'y', "ungetc at the end");
    CHECK(q_fgetc(f) == EOF && q_feof(f), "the end again");

    /* An error in the middle of a line. */
    q_rewind(f);
    in_parts = 0;
    q_fgetc(f);
    read_error = IO;
    CHECK(q_fgets(text, 20, f) == NULL && q_errno == -IO && !q_feof(f), "half a line");
    in_parts = 1;
    CHECK(q_fclose(f) == 0, "fclose");

    /* Before the first read there is room for one character, and not for more. */
    f = q_fopen("file", "r");
    CHECK(q_ungetc('1', f) == '1' && q_ungetc('2', f) == EOF, "ungetc");
    CHECK(q_fgetc(f) == '1' && q_fgetc(f) == 't' && q_fclose(f) == 0, "fgetc");
    f = q_fopen("file", "w");
    CHECK(q_fgetc(f) == EOF && q_errno == -ACCESS && q_ferror(f), "fgetc");
    CHECK(q_fgets(text, 20, f) == NULL && q_ungetc('x', f) == EOF, "fgets");
    q_fclose(f);

    /* A full disk shows when the buffer goes out, at the latest with fclose. */
    memset(large, 'x', sizeof(large) - 1);
    disk_size = 100;
    f = q_fopen("file", "w");
    CHECK(q_fwrite(large, 1, 200, f) == 200, "fwrite");
    CHECK(q_fflush(f) == EOF && q_errno == -NO_SPACE && q_ferror(f), "fflush: %d", q_errno);
    CHECK(files[find("file") - 1].size == 100, "%u bytes", files[find("file") - 1].size);
    CHECK(q_fclose(f) == 0, "fclose has nothing left to write");
    f = q_fopen("file", "w");
    q_fwrite(large, 1, 200, f);
    CHECK(q_fclose(f) == EOF && q_errno == -NO_SPACE, "fclose: %d", q_errno);
    f = q_fopen("file", "w");
    CHECK(q_fwrite(large, 1, sizeof(large) - 1, f) == BUFFER && q_ferror(f), "fwrite");
    q_fclose(f);
    f = q_fopen("file", "w");
    CHECK(q_fprintf(f, "%s", large) == -1 && q_errno == -NO_SPACE, "fprintf");
    q_fclose(f);
    f = q_fopen("file", "w");
    q_fwrite(large, 1, 200, f);
    CHECK(__flush_files() != 0, "all files");
    q_fclose(f);
    disk_size = UINT32_MAX;
}

/* ---------- the rest ---------- */

static void test_rest(void)
{
    char text[20];
    CHECK(q_sprintf(text, "%s-%03d", "ab", 7) == 6 && strcmp(text, "ab-007") == 0, "%s", text);
    CHECK(q_snprintf(text, 4, "%s", "abcdef") == 6 && strcmp(text, "abc") == 0, "%s", text);
    CHECK(q_snprintf(NULL, 0, "%d", 12345) == 5, "the length");

    /* C wants an fseek between a read and a write. Without it, ours do what one expects. */
    set_file("abcdef");
    QFILE *f = q_fopen("file", "r+");
    CHECK(q_fgetc(f) == 'a' && q_fputc('X', f) == 'X' && q_fgetc(f) == 'c', "read, write, read");
    CHECK(q_fseek(f, 0, 3) == -1 && q_errno == -INVALID && q_fgetc(f) == 'd', "%d", q_errno);
    CHECK(q_ftell(f) == 4 && q_fclose(f) == 0, "ftell");
    CHECK(memcmp(files[find("file") - 1].data, "aXcdef", 6) == 0, "the file");

    /* Several files at once, and fclose of one in the middle. */
    QFILE *a = q_fopen("a", "w"), *b = q_fopen("b", "w"), *c = q_fopen("file", "w");
    q_fputs("in a", a);
    q_fputs("in b", b);
    q_fputs("in c", c);
    CHECK(q_fclose(b) == 0 && files[find("b") - 1].size == 4, "b");
    CHECK(files[find("a") - 1].size == 0 && files[find("file") - 1].size == 0, "too early");
    CHECK(q_fflush(NULL) == 0, "fflush");
    CHECK(files[find("a") - 1].size == 4 && files[find("file") - 1].size == 4, "all files");
    CHECK(q_fclose(a) == 0 && q_fclose(c) == 0 && q_fflush(NULL) == 0, "fclose");

    CHECK(q_rename("a", "b") == -1 && q_errno == -EXISTS, "%d", q_errno);
    CHECK(q_remove("b") == 0 && !find("b") && q_rename("a", "b") == 0 && find("b"), "rename");
    CHECK(q_remove("a") == -1 && q_errno == -NOT_FOUND, "%d", q_errno);
    files[find("b") - 1].is_dir = 1;
    CHECK(q_remove("b") == 0 && !find("b"), "a directory");

    /* Without memory for the FILE, no handle is left open. */
    void **block, **all = NULL;
    no_memory = 1;
    while ((block = q_malloc(1000))) {
        *block = all;
        all = block;
    }
    CHECK(!q_fopen("file", "r") && q_errno == -NO_MEMORY, "%d", q_errno);
    for (int h = 3; h < HANDLES; h++)
        CHECK(!open_handle(h), "handle %d is open", h);
    while ((block = all)) {
        all = *block;
        q_free(block);
    }
    no_memory = 0;
}

static void remove_real_file(void)
{
    unlink(path);
}

int main(void)
{
    test_redirected();
    test_console();
    test_errors();
    test_rest();
    q_remove("file");
    /* A test that was killed leaves its file behind, and a later one can get the same number. */
    snprintf(path, sizeof(path), "/tmp/stdio_test.%d", (int)getpid());
    remove_real_file();
    atexit(remove_real_file);                   /* also after a failed check */
    test_random();
    printf("All tests of stdio passed, with %d calls.\n", calls);
    return 0;
}
