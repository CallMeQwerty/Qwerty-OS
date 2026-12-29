#ifndef QWERTY_SYS_H
#define QWERTY_SYS_H

#include <qwerty/abi.h>

/* The system calls of Qwerty OS as functions. They return 0 or a count, or one of the negative
 * SYS_ERR_ codes, which sys_error_text() turns into words. They leave errno alone: that belongs to
 * the functions of the C standard. qwerty/abi.h says which calls the kernel has.
 *
 * A path that does not start with a slash begins at the current directory.
 *
 * The parameters have two underscores, because a program can have a macro with any other name. The
 * comments leave them out. */

_Noreturn void sys_exit(int __status);
/* Returns how many bytes were written. If that is fewer than len, call it again for the rest: it
 * returns the error then, if there is one. */
int32_t sys_write(int __handle, const void *__buf, uint32_t __len);
/* Returns how many bytes were read, and 0 only at the end, or if len is 0. It can be fewer than len
 * before the end: the console gives a line at a time. */
int32_t sys_read(int __handle, void *__buf, uint32_t __len);
/* Never returns early. Counts in steps of 10 milliseconds. */
int sys_sleep(uint32_t __milliseconds);
/* The milliseconds since Qwerty OS has started. */
int sys_time(uint64_t *__milliseconds);
/* The date and time of the clock. */
int sys_date(struct sys_date *__out);

/* Starts the program at path and returns a handle for sys_wait, once it is loaded. argv and env end
 * with a NULL, and can be NULL if there are none. The new program gets handles[0] to handles[2] of
 * this one as its own 0 to 2, and no others. With -1 that number stays closed. It begins in the
 * current directory of this one. Arguments and environment of more than SYS_ARGS_MAX bytes are
 * SYS_ERR_NO_ROOM. */
int sys_spawn(const char *__path, char *const __argv[], char *const __env[],
              const int32_t __handles[3]);
/* Waits until the program has ended, and gives the handle back. Returns how it ended, a sys_ended,
 * and puts its status into *status, unless status is NULL.
 *
 * If it has not ended after so many milliseconds, that is no error: the result is
 * SYS_ENDED_NOT_YET, and *status stays as it was. With 0 the call only looks, and with
 * SYS_WAIT_FOREVER it has no limit. It counts in steps of 10 milliseconds. After SYS_ENDED_NOT_YET
 * or an error the handle is still there, to wait again. */
int sys_wait(int __handle, int32_t *__status, uint32_t __milliseconds);

/* Opens a file, or a directory with SYS_OPEN_READ alone, and returns a handle. */
int sys_open(const char *__path, int __flags);
int sys_close(int __handle);
/* Moves the position to *offset bytes from whence, and puts the new position into *offset. */
int sys_seek(int __handle, int64_t *__offset, enum sys_whence __whence);
int sys_truncate(int __handle, uint32_t __size);
int sys_stat(const char *__path, struct sys_stat *__out);
int sys_fstat(int __handle, struct sys_stat *__out);
/* Reads the next entries of a directory. Returns how many, and 0 only at the end. It can be fewer
 * than max before that. A max of 0 is SYS_ERR_INVALID. */
int sys_readdir(int __handle, struct sys_dirent *__out, uint32_t __max);

int sys_mkdir(const char *__path);
int sys_unlink(const char *__path);
int sys_rmdir(const char *__path);
int sys_rename(const char *__from, const char *__to);
/* Returns 1 if both paths lead to the same file or directory, 0 if not, and an error if one of them
 * leads nowhere. a.txt and A.TXT are one file on a FAT32 disk, so a program that copies has to ask
 * before it empties the target. */
int sys_same(const char *__a, const char *__b);
int sys_chdir(const char *__path);
/* Returns the length of the path, or SYS_ERR_NO_ROOM if it does not fit with its NUL. A buffer of
 * SYS_PATH_MAX bytes is always large enough. */
int sys_getcwd(char *__buf, uint32_t __size);

/* Asks for size bytes, in whole pages of 4 KiB and filled with zeros, and puts their address into
 * *address. A size of 0 is SYS_ERR_INVALID. */
int sys_map(uint32_t __size, void **__address);
/* Gives whole pages from sys_map back, all of them or a part. If one of them is not from there, it
 * is SYS_ERR_INVALID and nothing changes. */
int sys_unmap(void *__address, uint32_t __size);

/* Words for a person, without a capital or a full stop, for a SYS_ERR_ code. Never NULL. */
const char *sys_error_text(int __error);

#endif
