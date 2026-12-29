#ifndef QWERTY_ABI_H
#define QWERTY_ABI_H

#include <stddef.h>
#include <stdint.h>

/* What the kernel and the programs agree on: the system calls, their errors and their structs. The
 * kernel includes this header too, so nothing in it needs the C library.
 *
 * A program puts the number of the call into eax and its arguments into ebx, ecx, edx, esi and edi,
 * in this order, and executes int 0x80. The kernel ignores the registers that a call does not use,
 * and always will. The result comes back in eax, and every other register keeps its value. A
 * negative result is one of the SYS_ERR_ codes. What does not fit into 31 bits goes to memory that
 * the program names: a uint64_t, or an address. The comments below are short: what a call does
 * exactly, also with a size of 0 or after an error, is at its function in sdk/include/qwerty/sys.h.
 *
 * A program keeps the numbers that it was built with. So what the kernel has never changes again:
 * a new call gets the next number, and a struct keeps its layout.
 *
 * The kernel does not have all of these calls yet (docs/architecture/processes.md). Until it has
 * one, its number and its arguments are a plan and can still change, except for the number 20. A
 * call that the kernel does not know returns SYS_ERR_BAD_CALL, which is how a program finds out. */

/* Handles are small numbers for what a program has open: a file, the console, another program. */
enum sys_call {
    SYS_EXIT = 1,                               /* int32_t status; does not return */
    SYS_WRITE = 2,                              /* handle, bytes, uint32_t len; how many */
    SYS_SLEEP = 3,                              /* uint32_t milliseconds */
    SYS_TIME = 4,                               /* uint64_t *milliseconds since the start */

    SYS_SPAWN = 5,                              /* path, argv, env, int32_t handles[3]; a handle */
    SYS_WAIT = 6,                               /* handle, int32_t *status, uint32_t milliseconds;
                                                 * a sys_ended */
    SYS_OPEN = 7,                               /* path, SYS_OPEN_ flags; a handle */
    SYS_READ = 8,                               /* handle, buffer, uint32_t len; how many */
    SYS_CLOSE = 9,                              /* handle */

    SYS_SEEK = 10,                              /* handle, int64_t *offset, a sys_whence */
    SYS_TRUNCATE = 11,                          /* handle, uint32_t size */
    SYS_STAT = 12,                              /* path, struct sys_stat * */
    SYS_FSTAT = 13,                             /* handle, struct sys_stat * */
    SYS_READDIR = 14,                           /* handle, struct sys_dirent *, room; how many */
    SYS_MKDIR = 15,                             /* path */
    SYS_UNLINK = 16,                            /* path of a file */
    SYS_RMDIR = 17,                             /* path of an empty directory */
    SYS_RENAME = 18,                            /* old path, new path */
    SYS_CHDIR = 19,                             /* path */
    /* buffer, uint32_t size; length without the NUL. With a size of 0 it is always an error. This
     * number is final: on Linux it is getpid, which is never an error, so the first instructions of
     * a program can tell where they are. */
    SYS_GETCWD = 20,
    SYS_MAP = 21,                               /* uint32_t size, void **address */
    SYS_UNMAP = 22,                             /* address, uint32_t size */
    SYS_DATE = 23,                              /* struct sys_date * */
    SYS_SAME = 24,                              /* two paths; 1 if they lead to one file, or 0 */
};

enum sys_error {
    /* These are the codes of the kernel's fs/vfs.h, which can get more. */
    SYS_ERR_NOT_FOUND = -1,                     /* no file or directory has that name */
    SYS_ERR_EXISTS = -2,                        /* something has that name already */
    SYS_ERR_NOT_DIR = -3,                       /* a file where a directory has to be */
    SYS_ERR_IS_DIR = -4,                        /* a directory where a file has to be */
    SYS_ERR_NOT_EMPTY = -5,                     /* SYS_RMDIR of a directory with entries */
    SYS_ERR_BUSY = -6,                          /* a mount point, or the root */
    SYS_ERR_INTO_ITSELF = -7,                   /* a directory moved below itself */
    SYS_ERR_CROSS_FS = -8,                      /* SYS_RENAME to another file system */
    SYS_ERR_NAME = -9,                          /* the file system does not allow the name */
    SYS_ERR_NAME_TOO_LONG = -10,                /* a name, or a path beyond SYS_PATH_MAX */
    SYS_ERR_PATH = -11,                         /* only in the kernel: not an absolute path */
    SYS_ERR_INVALID = -12,                      /* an argument makes no sense */
    SYS_ERR_BAD_HANDLE = -13,                   /* not open, or of the wrong kind for the call */
    SYS_ERR_ACCESS = -14,                       /* not opened for reading, or for writing */
    SYS_ERR_TOO_MANY_OPEN = -15,                /* no handle is left */
    SYS_ERR_TOO_MANY_MOUNTS = -16,
    SYS_ERR_TOO_BIG = -17,                      /* a file would get larger than 4 GiB */
    SYS_ERR_NO_MEMORY = -18,
    SYS_ERR_NO_SPACE = -19,                     /* the disk is full */
    SYS_ERR_READ_ONLY = -20,                    /* a write to a read-only file or file system */
    SYS_ERR_IO = -21,                           /* the disk failed */
    SYS_ERR_DAMAGED = -22,                      /* what is on the disk makes no sense */
    SYS_ERR_KEPT = -23,                         /* a command needs it as it is until it is done */

    /* These belong to the calls themselves. */
    SYS_ERR_BAD_CALL = -100,                    /* the kernel has no call with that number */
    SYS_ERR_BAD_POINTER = -101,                 /* an address that the program cannot use */
    SYS_ERR_STOPPED = -102,                     /* only in the kernel: the program has to end */
    SYS_ERR_NO_ROOM = -103,                     /* for the path, or for the arguments */
    SYS_ERR_TOO_MANY = -104,                    /* SYS_SPAWN while too many programs run */

    /* Why SYS_SPAWN cannot start a file. */
    SYS_ERR_NOT_PROGRAM = -200,                 /* no ELF file, or one that nobody can start */
    SYS_ERR_PROGRAM_OTHER_CPU = -201,
    SYS_ERR_PROGRAM_DYNAMIC = -202,             /* has to be linked or moved when it starts */
    SYS_ERR_PROGRAM_FOREIGN = -203,             /* correct, but not laid out for Qwerty OS */
    SYS_ERR_PROGRAM_DAMAGED = -204,             /* against the format, or cut off */
    SYS_ERR_PROGRAM_TOO_LARGE = -205,           /* would reach its stack */
};

/* The handles that a program finds open: whoever starts it chooses what they are. */
enum { SYS_HANDLE_IN = 0, SYS_HANDLE_OUT = 1, SYS_HANDLE_ERROR = 2 };

#define SYS_PATH_MAX 4096                       /* bytes of a path, with its NUL */
#define SYS_NAME_MAX 255                        /* bytes of one name in it */
/* Bytes for the arguments and the environment of a program: all strings with their NULs, and 4 for
 * argc, for each pointer and for the NULL after each list. */
#define SYS_ARGS_MAX 16384

/* A program lies between these two, with its stack at the end. The stack does not grow, and the
 * page below it stays free. */
#define SYS_PROGRAM_START 0x00400000u
#define SYS_PROGRAM_END   0xBFFFF000u
#define SYS_STACK_SIZE    0x00040000u

/* For SYS_OPEN: one or both of the first two, and any of the others. */
#define SYS_OPEN_READ      0x01
#define SYS_OPEN_WRITE     0x02
#define SYS_OPEN_CREATE    0x04                 /* make the file if there is none */
#define SYS_OPEN_EXCLUSIVE 0x08                 /* with CREATE: fail if there is one */
#define SYS_OPEN_TRUNCATE  0x10                 /* with WRITE: empty the file */
#define SYS_OPEN_APPEND    0x20                 /* with WRITE: always write at the end */

enum sys_whence { SYS_SEEK_START = 0, SYS_SEEK_CURRENT = 1, SYS_SEEK_END = 2 };
enum sys_type { SYS_TYPE_FILE = 0, SYS_TYPE_DIR = 1, SYS_TYPE_CONSOLE = 2 };

/* How a program ended, and what its status is. */
enum sys_ended {
    SYS_ENDED_EXIT = 0,                         /* by itself: what it gave to SYS_EXIT */
    SYS_ENDED_FAULT = 1,                        /* by a mistake: the number of the exception */
    SYS_ENDED_STOPPED = 2,                      /* somebody stopped it */
    SYS_ENDED_NOT_YET = 3,                      /* it still runs: the time of SYS_WAIT was over */
};

#define SYS_WAIT_FOREVER 0xFFFFFFFFu            /* as the milliseconds of SYS_WAIT: no limit */

/* The structs look the same to every compiler: they have fields of a fixed width only, a field of
 * 64 bits would stand at a multiple of 8, and nothing is left for the compiler to fill. None of
 * them can grow once a program uses it, so two have room for what FAT32 knows and the kernel does
 * not tell yet. */

struct sys_stat {
    uint32_t type;                              /* a sys_type */
    uint32_t size;                              /* bytes in a file; 0 for everything else */
    /* 0; room for the time of the last change, where 0 will mean that it is not known. */
    uint32_t reserved[2];
};

struct sys_dirent {
    uint32_t type;                              /* these three as in sys_stat */
    uint32_t size;
    uint32_t reserved[2];
    char name[SYS_NAME_MAX + 1];
};

struct sys_date {
    int32_t year;                               /* 2000 to 2099 */
    int32_t month;                              /* from 1 */
    int32_t day;                                /* from 1 */
    int32_t hour;
    int32_t minute;
    int32_t second;
};

#define SYS_LAYOUT(what) _Static_assert(what, "programs rely on this layout")
SYS_LAYOUT(offsetof(struct sys_stat, type) == 0 && offsetof(struct sys_stat, size) == 4);
SYS_LAYOUT(offsetof(struct sys_stat, reserved) == 8 && sizeof(struct sys_stat) == 16);
SYS_LAYOUT(offsetof(struct sys_dirent, type) == 0 && offsetof(struct sys_dirent, size) == 4);
SYS_LAYOUT(offsetof(struct sys_dirent, reserved) == 8 && offsetof(struct sys_dirent, name) == 16);
SYS_LAYOUT(sizeof(struct sys_dirent) == 272);
SYS_LAYOUT(offsetof(struct sys_date, year) == 0 && offsetof(struct sys_date, month) == 4);
SYS_LAYOUT(offsetof(struct sys_date, day) == 8 && offsetof(struct sys_date, hour) == 12);
SYS_LAYOUT(offsetof(struct sys_date, minute) == 16 && offsetof(struct sys_date, second) == 20);
SYS_LAYOUT(sizeof(struct sys_date) == 24);

#endif
