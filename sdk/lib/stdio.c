#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <qwerty/sys.h>

#include "internal.h"
#include "lib/printf.h"

struct __file {
    int handle;
    int flags;
    /* While reading, buf[pos] to buf[end - 1] is what the program has not got yet. While writing,
     * buf[0] to buf[pos - 1] is what the kernel has not got yet. */
    int pos, end;
    unsigned char *buf;                         /* BUFSIZ bytes, and one more for ungetc */
    FILE *next;                                 /* of those from fopen */
};

enum {
    CAN_READ = 1, CAN_WRITE = 2,
    READING = 4, WRITING = 8,                   /* what is in the buffer; at most one of them */
    AT_END = 16, FAILED = 32,                   /* for feof and ferror */
    ASK = 64,                                   /* nobody has looked yet whether it is... */
    CONSOLE = 128,                              /* ...the console, which gets each line at once */
    AT_ONCE = 256,                              /* no text waits after a call */
    LINE = 512,                                 /* a line for the console has ended */
};

_Static_assert(SEEK_SET == SYS_SEEK_START && SEEK_CUR == SYS_SEEK_CURRENT &&
               SEEK_END == SYS_SEEK_END, "fseek gives the kernel another whence");
_Static_assert(FILENAME_MAX == SYS_PATH_MAX, "stdio.h has another length of a path");

static unsigned char buffers[3][1 + BUFSIZ];
static FILE standard[3] = {
    { .handle = SYS_HANDLE_IN, .flags = CAN_READ | ASK, .buf = buffers[0] },
    { .handle = SYS_HANDLE_OUT, .flags = CAN_WRITE | ASK, .buf = buffers[1] },
    { .handle = SYS_HANDLE_ERROR, .flags = CAN_WRITE | AT_ONCE, .buf = buffers[2] },
};
FILE *stdin = &standard[0], *stdout = &standard[1], *stderr = &standard[2];

static FILE *opened;                            /* by fopen */

/* ---------- the buffer ---------- */

static int fail(FILE *f, int error)
{
    f->flags |= FAILED;
    errno = -error;
    return EOF;
}

/* Gives the kernel what waits. After an error it is lost: to keep it could only fill the buffer. */
static int flush(FILE *f)
{
    int len = f->flags & WRITING ? f->pos : 0, n;
    f->flags &= ~LINE;
    if (len)
        f->pos = 0;
    for (int at = 0; at < len; at += n) {
        n = sys_write(f->handle, f->buf + at, (uint32_t)(len - at));
        if (n <= 0)
            return fail(f, n ? n : SYS_ERR_IO);
    }
    return 0;
}

static int flush_all(void)
{
    int result = 0;
    for (int i = 0; i < 3; i++)
        result |= flush(&standard[i]);
    for (FILE *f = opened; f; f = f->next)
        result |= flush(f);
    return result;
}

static void ask(FILE *f)
{
    struct sys_stat st;
    if ((f->flags & ASK) && sys_fstat(f->handle, &st) == 0 && st.type == SYS_TYPE_CONSOLE)
        f->flags |= CONSOLE;
    f->flags &= ~ASK;
}

static int start_reading(FILE *f)
{
    if (f->flags & READING)
        return 0;
    if (!(f->flags & CAN_READ))
        return fail(f, SYS_ERR_ACCESS);
    if (flush(f))
        return EOF;
    ask(f);
    f->flags = (f->flags & ~WRITING) | READING;
    f->pos = f->end = 1;                        /* so that ungetc has room */
    return 0;
}

/* The kernel is further than the program, which has not got all of the buffer yet. */
static int64_t ahead(const FILE *f)
{
    return f->flags & READING ? f->end - f->pos : 0;
}

static int start_writing(FILE *f)
{
    if (f->flags & WRITING)
        return 0;
    if (!(f->flags & CAN_WRITE))
        return fail(f, SYS_ERR_ACCESS);
    int64_t back = -ahead(f);
    int error = back ? sys_seek(f->handle, &back, SYS_SEEK_CURRENT) : 0;
    if (error < 0)
        return fail(f, error);
    ask(f);
    f->flags = (f->flags & ~READING) | WRITING;
    f->pos = 0;
    __flush_files = flush_all;                  /* for exit */
    return 0;
}

/* Reads on, once the buffer is empty. */
static int fill(FILE *f)
{
    if (f->flags & AT_END)
        return EOF;
    if ((f->flags & CONSOLE) && (stdout->flags & CONSOLE))
        flush(stdout);                          /* a question has to be there before the answer */
    int n = sys_read(f->handle, f->buf + 1, BUFSIZ);
    if (n < 0)
        return fail(f, n);
    if (n == 0) {
        f->flags |= AT_END;
        return EOF;
    }
    f->pos = 1;
    f->end = 1 + n;
    return 0;
}

/* Puts c into the buffer of a file that is WRITING. */
static int put(FILE *f, char c)
{
    if (f->pos == BUFSIZ && flush(f))
        return EOF;
    f->buf[f->pos++] = (unsigned char)c;
    if (c == '\n' && (f->flags & CONSOLE))
        f->flags |= LINE;
    return 0;
}

/* The end of each function that has written something. */
static int finish(FILE *f)
{
    return f->flags & (AT_ONCE | LINE) ? flush(f) : 0;
}

/* ---------- open and close ---------- */

/* The SYS_OPEN_ flags for a mode, or 0 if it is none. */
static int parse_mode(const char *mode)
{
    int flags;
    switch (*mode++) {
    case 'r':
        flags = SYS_OPEN_READ;
        break;
    case 'w':
        flags = SYS_OPEN_WRITE | SYS_OPEN_CREATE | SYS_OPEN_TRUNCATE;
        break;
    case 'a':
        flags = SYS_OPEN_WRITE | SYS_OPEN_CREATE | SYS_OPEN_APPEND;
        break;
    default:
        return 0;
    }
    for (; *mode; mode++) {
        if (*mode == '+')
            flags |= SYS_OPEN_READ | SYS_OPEN_WRITE;
        else if (*mode == 'x' && (flags & SYS_OPEN_CREATE))
            flags |= SYS_OPEN_EXCLUSIVE;
        else if (*mode != 'b')
            return 0;
    }
    return flags;
}

FILE *fopen(const char *restrict path, const char *restrict mode)
{
    int flags = parse_mode(mode);
    if (!flags) {
        errno = EINVAL;
        return NULL;
    }
    FILE *f = malloc(sizeof(*f) + 1 + BUFSIZ);
    if (!f)
        return NULL;
    int handle = sys_open(path, flags);
    if (handle < 0) {
        free(f);
        errno = -handle;
        return NULL;
    }
    if ((flags & (SYS_OPEN_APPEND | SYS_OPEN_READ)) == SYS_OPEN_APPEND) {
        int64_t end = 0;                        /* so that ftell gives the size */
        sys_seek(handle, &end, SYS_SEEK_END);
    }
    *f = (FILE){ .handle = handle, .buf = (unsigned char *)(f + 1), .next = opened };
    f->flags = (flags & SYS_OPEN_READ ? CAN_READ : 0) | (flags & SYS_OPEN_WRITE ? CAN_WRITE : 0);
    opened = f;
    return f;
}

int fclose(FILE *f)
{
    int result = flush(f), error = sys_close(f->handle);
    if (error < 0)
        result = fail(f, error);
    f->flags = 0;                               /* one of the first three stays, but is no use */
    for (FILE **at = &opened; *at; at = &(*at)->next) {
        if (*at == f) {
            *at = f->next;
            free(f);
            break;
        }
    }
    return result;
}

int fflush(FILE *f)
{
    return f ? flush(f) : flush_all();
}

/* ---------- read ---------- */

int fgetc(FILE *f)
{
    if (start_reading(f) || (f->pos == f->end && fill(f)))
        return EOF;
    return f->buf[f->pos++];
}

int getc(FILE *f)
{
    return fgetc(f);
}

int getchar(void)
{
    return fgetc(stdin);
}

int ungetc(int c, FILE *f)
{
    if (c == EOF || start_reading(f) || f->pos == 0)
        return EOF;
    f->flags &= ~AT_END;
    return f->buf[--f->pos] = (unsigned char)c;
}

char *fgets(char *restrict s, int size, FILE *restrict f)
{
    int n = 0, c = 0;
    if (size < 1)
        return NULL;
    while (n < size - 1 && c != '\n' && (c = fgetc(f)) != EOF)
        s[n++] = (char)c;
    if (c == EOF && (n == 0 || !(f->flags & AT_END)))
        return NULL;
    s[n] = '\0';
    return s;
}

size_t fread(void *restrict to, size_t size, size_t count, FILE *restrict f)
{
    size_t bytes, done = 0;
    if (__builtin_mul_overflow(size, count, &bytes))
        bytes = SIZE_MAX;                       /* no file has that much */
    while (done < bytes && !start_reading(f) && (f->pos < f->end || !fill(f))) {
        size_t n = (size_t)(f->end - f->pos);
        if (n > bytes - done)
            n = bytes - done;
        memcpy((char *)to + done, f->buf + f->pos, n);
        f->pos += (int)n;
        done += n;
    }
    return size ? done / size : 0;
}

/* ---------- write ---------- */

/* Writes len bytes, and returns how many of them went well. */
static size_t write(FILE *f, const char *from, size_t len)
{
    size_t done = 0;
    if (!len || start_writing(f))
        return 0;
    while (done < len && !put(f, from[done]))
        done++;
    return finish(f) ? 0 : done;
}

int fputc(int c, FILE *f)
{
    char byte = (char)c;
    return write(f, &byte, 1) ? (unsigned char)c : EOF;
}

int putc(int c, FILE *f)
{
    return fputc(c, f);
}

int putchar(int c)
{
    return fputc(c, stdout);
}

int fputs(const char *restrict s, FILE *restrict f)
{
    size_t len = strlen(s);
    return write(f, s, len) == len ? 0 : EOF;
}

int puts(const char *s)
{
    return printf("%s\n", s) < 0 ? EOF : 0;
}

size_t fwrite(const void *restrict from, size_t size, size_t count, FILE *restrict f)
{
    return size ? write(f, from, size * count) / size : 0;
}

struct target {
    FILE *f;
    int count;                                  /* -1 after an error */
};

static void emit(char c, void *ctx)
{
    struct target *t = ctx;
    if (t->count >= 0 && put(t->f, c))
        t->count = -1;
    if (t->count >= 0 && t->count < INT_MAX)
        t->count++;
}

int vfprintf(FILE *restrict f, const char *restrict format, va_list args)
{
    struct target t = { f, 0 };
    if (start_writing(f))
        return -1;
    vformat(emit, &t, format, args);
    return finish(f) ? -1 : t.count;
}

int vprintf(const char *restrict format, va_list args)
{
    return vfprintf(stdout, format, args);
}

int fprintf(FILE *restrict f, const char *restrict format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vfprintf(f, format, args);
    va_end(args);
    return n;
}

int printf(const char *restrict format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vfprintf(stdout, format, args);
    va_end(args);
    return n;
}

int vsprintf(char *restrict to, const char *restrict format, va_list args)
{
    return vsnprintf(to, INT_MAX, format, args);
}

int sprintf(char *restrict to, const char *restrict format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsprintf(to, format, args);
    va_end(args);
    return n;
}

/* ---------- where it is, and how it went ---------- */

int fseek(FILE *f, long offset, int whence)
{
    int64_t to = offset;
    if (flush(f))
        return -1;
    if (whence == SEEK_CUR)
        to -= ahead(f);
    int error = sys_seek(f->handle, &to, (enum sys_whence)whence);
    if (error < 0) {
        errno = -error;
        return -1;
    }
    f->flags &= ~(READING | WRITING | AT_END);
    return 0;
}

long ftell(FILE *f)
{
    int64_t at = 0;
    if (flush(f))
        return -1;
    int error = sys_seek(f->handle, &at, SYS_SEEK_CURRENT);
    at -= ahead(f);
    if (error == 0 && at > LONG_MAX)
        error = SYS_ERR_TOO_BIG;
    if (error < 0) {
        errno = -error;
        return -1;
    }
    return (long)at;
}

void rewind(FILE *f)
{
    fseek(f, 0, SEEK_SET);
    clearerr(f);
}

int feof(FILE *f)
{
    return (f->flags & AT_END) != 0;
}

int ferror(FILE *f)
{
    return (f->flags & FAILED) != 0;
}

void clearerr(FILE *f)
{
    f->flags &= ~(AT_END | FAILED);
}

/* ---------- without a FILE ---------- */

static int result(int error)
{
    if (error == 0)
        return 0;
    errno = -error;
    return -1;
}

int remove(const char *path)
{
    int error = sys_unlink(path);
    return result(error == SYS_ERR_IS_DIR ? sys_rmdir(path) : error);
}

int rename(const char *from, const char *to)
{
    return result(sys_rename(from, to));
}

void perror(const char *text)
{
    int named = text && *text;
    fprintf(stderr, "%s%s%s\n", named ? text : "", named ? ": " : "", strerror(errno));
}
