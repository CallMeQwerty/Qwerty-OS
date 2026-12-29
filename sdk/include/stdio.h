#ifndef _STDIO_H
#define _STDIO_H

#include <stdarg.h>
#include <stddef.h>

/* The console and files, with a buffer for each. What a program writes to the console appears at
 * the end of a line and before the program reads from it, and stderr at once. What it writes to a
 * file is there after fflush, fclose or the end of the program. If that goes wrong, only these say
 * so. Where a function returns EOF, NULL or -1 for an error, errno says which. */

typedef struct __file FILE;

#define EOF          (-1)
#define BUFSIZ       4096
#define FOPEN_MAX    8
#define FILENAME_MAX 4096
#define SEEK_SET     0
#define SEEK_CUR     1
#define SEEK_END     2

extern FILE *__stdin, *__stdout, *__stderr;
#define stdin  __stdin
#define stdout __stdout
#define stderr __stderr

/* mode is r, w or a, and behind it any of + b x, as in C. The b changes nothing. */
FILE *fopen(const char *restrict path, const char *restrict mode);
int   fclose(FILE *f);
int   fflush(FILE *f);                          /* NULL: all files */

int    fgetc(FILE *f);
int    getc(FILE *f);
int    getchar(void);
int    ungetc(int c, FILE *f);                  /* one character is sure to have room */
char  *fgets(char *restrict s, int size, FILE *restrict f);
size_t fread(void *restrict to, size_t size, size_t count, FILE *restrict f);

int    fputc(int c, FILE *f);
int    putc(int c, FILE *f);
int    putchar(int c);
int    fputs(const char *restrict s, FILE *restrict f);
int    puts(const char *s);
size_t fwrite(const void *restrict from, size_t size, size_t count, FILE *restrict f);

/* %c %s %d %i %u %x %X %o %p %% with the flags, sizes, width and precision of C. The compiler also
 * accepts these without a warning, but they do not work:
 * - %f and its relatives, and %n: they come out as they stand in the format, and their argument is
 *   left out.
 * - %Lf: from there on, all of the format comes out as it stands.
 * - %ls and %lc: the same as %s and %c, because there are no wide characters. */
int printf(const char *restrict format, ...);
int fprintf(FILE *restrict f, const char *restrict format, ...);
int sprintf(char *restrict to, const char *restrict format, ...);
int snprintf(char *restrict to, size_t size, const char *restrict format, ...);
int vprintf(const char *restrict format, va_list args);
int vfprintf(FILE *restrict f, const char *restrict format, va_list args);
int vsprintf(char *restrict to, const char *restrict format, va_list args);
int vsnprintf(char *restrict to, size_t size, const char *restrict format, va_list args);

int  fseek(FILE *f, long offset, int whence);
long ftell(FILE *f);
void rewind(FILE *f);
int  feof(FILE *f);
int  ferror(FILE *f);
void clearerr(FILE *f);

int  remove(const char *path);                  /* a file or an empty directory */
int  rename(const char *from, const char *to);
void perror(const char *text);

#endif
