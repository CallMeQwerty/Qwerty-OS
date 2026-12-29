#ifndef _ERRNO_H
#define _ERRNO_H

/* Why a function of the C standard failed. What comes from a system call is its SYS_ERR_ code
 * without the minus. */
extern int errno;

#define ENOENT       1
#define EEXIST       2
#define ENOTDIR      3
#define EISDIR       4
#define ENOTEMPTY    5
#define EBUSY        6
#define EXDEV        8
#define ENAMETOOLONG 10
#define EINVAL       12
#define EBADF        13
#define EACCES       14
#define EMFILE       15
#define EFBIG        17
#define ENOMEM       18
#define ENOSPC       19
#define EROFS        20
#define EIO          21
#define ENOSYS       100
#define EFAULT       101
#define EINTR        102
#define EAGAIN       104
#define ENOEXEC      110

/* These never come from a call. */
#define EDOM         1001
#define ERANGE       1002
#define EILSEQ       1003

#endif
