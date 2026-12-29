#include <errno.h>
#include <string.h>

#include <qwerty/sys.h>

int errno;

#define SAME(name, code) _Static_assert(name == -(code), "errno.h has another " #name)
SAME(ENOENT, SYS_ERR_NOT_FOUND);
SAME(EEXIST, SYS_ERR_EXISTS);
SAME(ENOTDIR, SYS_ERR_NOT_DIR);
SAME(EISDIR, SYS_ERR_IS_DIR);
SAME(ENOTEMPTY, SYS_ERR_NOT_EMPTY);
SAME(EBUSY, SYS_ERR_BUSY);
SAME(EXDEV, SYS_ERR_CROSS_FS);
SAME(ENAMETOOLONG, SYS_ERR_NAME_TOO_LONG);
SAME(EINVAL, SYS_ERR_INVALID);
SAME(EBADF, SYS_ERR_BAD_HANDLE);
SAME(EACCES, SYS_ERR_ACCESS);
SAME(EMFILE, SYS_ERR_TOO_MANY_OPEN);
SAME(EFBIG, SYS_ERR_TOO_BIG);
SAME(ENOMEM, SYS_ERR_NO_MEMORY);
SAME(ENOSPC, SYS_ERR_NO_SPACE);
SAME(EROFS, SYS_ERR_READ_ONLY);
SAME(EIO, SYS_ERR_IO);
SAME(ENOSYS, SYS_ERR_BAD_CALL);
SAME(EFAULT, SYS_ERR_BAD_POINTER);
SAME(EINTR, SYS_ERR_STOPPED);
SAME(EAGAIN, SYS_ERR_TOO_MANY);
SAME(ENOEXEC, SYS_ERR_NOT_PROGRAM);

/* The words are those of vfs_error_text() in the kernel, where it has the code too. */
const char *sys_error_text(int error)
{
    /* No default: the compiler warns about a code without a text. */
    switch ((enum sys_error)error) {
    case SYS_ERR_NOT_FOUND:
        return "no such file or directory";
    case SYS_ERR_EXISTS:
        return "already exists";
    case SYS_ERR_NOT_DIR:
        return "not a directory";
    case SYS_ERR_IS_DIR:
        return "is a directory";
    case SYS_ERR_NOT_EMPTY:
        return "the directory is not empty";
    case SYS_ERR_BUSY:
        return "in use by the system";
    case SYS_ERR_INTO_ITSELF:
        return "a directory cannot be moved into itself";
    case SYS_ERR_CROSS_FS:
        return "the new path is on another file system";
    case SYS_ERR_NAME:
        return "the name has characters that are not allowed";
    case SYS_ERR_NAME_TOO_LONG:
        return "the name is too long";
    case SYS_ERR_PATH:
        return "not an absolute path";
    case SYS_ERR_INVALID:
        return "invalid argument";
    case SYS_ERR_BAD_HANDLE:
        return "not an open file";
    case SYS_ERR_ACCESS:
        return "not opened for this";
    case SYS_ERR_TOO_MANY_OPEN:
        return "too many open files";
    case SYS_ERR_TOO_MANY_MOUNTS:
        return "too many mounted file systems";
    case SYS_ERR_TOO_BIG:
        return "the file is too large";
    case SYS_ERR_NO_MEMORY:
        return "out of memory";
    case SYS_ERR_NO_SPACE:
        return "the disk is full";
    case SYS_ERR_READ_ONLY:
        return "read-only";
    case SYS_ERR_IO:
        return "the disk failed";
    case SYS_ERR_DAMAGED:
        return "the file system is damaged";
    case SYS_ERR_KEPT:
        return "a command is still using it";
    case SYS_ERR_BAD_CALL:
        return "this version of Qwerty OS cannot do that";
    case SYS_ERR_BAD_POINTER:
        return "a bad address";
    case SYS_ERR_STOPPED:
        return "the program was stopped";
    case SYS_ERR_NO_ROOM:
        return "there is not enough room";
    case SYS_ERR_TOO_MANY:
        return "too many programs are running";
    case SYS_ERR_NOT_PROGRAM:
        return "not a program";
    case SYS_ERR_PROGRAM_OTHER_CPU:
        return "the program is for another processor";
    case SYS_ERR_PROGRAM_DYNAMIC:
        return "the program needs a dynamic linker";
    case SYS_ERR_PROGRAM_FOREIGN:
        return "the program was not built for Qwerty OS";
    case SYS_ERR_PROGRAM_DAMAGED:
        return "the program is damaged";
    case SYS_ERR_PROGRAM_TOO_LARGE:
        return "the program is too large";
    }
    return error >= 0 ? "no error" : "unknown error";
}

char *strerror(int error)
{
    if (error == EDOM)
        return "the function has no result for this number";
    if (error == ERANGE)
        return "the result is too large";
    if (error == EILSEQ)
        return "these bytes are no character";
    return (char *)(error < 0 ? "unknown error" : sys_error_text(-error));
}
