#ifndef _STDIO_H
#define _STDIO_H

#define __need_size_t
#define __need_NULL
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
FILE *fopen(const char *__restrict __path, const char *__restrict __mode);
int   fclose(FILE *__f);
int   fflush(FILE *__f);                        /* NULL: all files */

int    fgetc(FILE *__f);
int    getc(FILE *__f);
int    getchar(void);
int    ungetc(int __c, FILE *__f);              /* one character is sure to have room */
char  *fgets(char *__restrict __s, int __size, FILE *__restrict __f);
size_t fread(void *__restrict __to, size_t __size, size_t __count, FILE *__restrict __f);

int    fputc(int __c, FILE *__f);
int    putc(int __c, FILE *__f);
int    putchar(int __c);
int    fputs(const char *__restrict __s, FILE *__restrict __f);
int    puts(const char *__s);
size_t fwrite(const void *__restrict __from, size_t __size, size_t __count, FILE *__restrict __f);

/* %c %s %d %i %u %x %X %o %p %% with the flags, sizes, width and precision of C. The compiler also
 * accepts these without a warning, but they do not work:
 * - %f and its relatives, and %n: they come out as they stand in the format, and their argument is
 *   left out.
 * - %Lf: from there on, all of the format comes out as it stands.
 * - %ls and %lc: the same as %s and %c, because there are no wide characters. */
int printf(const char *__restrict __format, ...);
int fprintf(FILE *__restrict __f, const char *__restrict __format, ...);
int sprintf(char *__restrict __to, const char *__restrict __format, ...);
int snprintf(char *__restrict __to, size_t __size, const char *__restrict __format, ...);
int vprintf(const char *__restrict __format, __builtin_va_list __args);
int vfprintf(FILE *__restrict __f, const char *__restrict __format, __builtin_va_list __args);
int vsprintf(char *__restrict __to, const char *__restrict __format, __builtin_va_list __args);
int vsnprintf(char *__restrict __to, size_t __size, const char *__restrict __format,
              __builtin_va_list __args);

int  fseek(FILE *__f, long __offset, int __whence);
long ftell(FILE *__f);
void rewind(FILE *__f);
int  feof(FILE *__f);
int  ferror(FILE *__f);
void clearerr(FILE *__f);

int  remove(const char *__path);                /* a file or an empty directory */
int  rename(const char *__from, const char *__to);
void perror(const char *__text);

#endif
