#ifndef QWERTY_FS_VFS_H
#define QWERTY_FS_VFS_H

#include <stdint.h>

/* The virtual file system: one API for the files of every mounted file system. The shell
 * and the apps use this header; fs/filesystem.h is what a file system implements.
 *
 * Paths are absolute: they start with '/', the only separator. Repeated slashes count as
 * one, "." is the directory itself and ".." the one above it, which for the root is the
 * root. Every name before a ".." must exist and be a directory. A slash at the end says that
 * the path names a directory. How names compare and which characters they may have is up to
 * the file system they are in.
 *
 * Functions return 0 or a count, or one of the negative VFS_ERR_ codes, which
 * vfs_error_text() turns into words. When a call succeeds, the file system has handed the
 * whole change to its device: contents, size and directory entry. Nothing waits in kernel
 * memory, because a session ends whenever the QEMU window is closed.
 *
 * A call that fails changes nothing, with one exception: if the device fails in the middle of
 * a change, a part of it may be done. The tree is still usable then, and no other file is
 * damaged.
 *
 * Any thread may call it. One call runs at a time, whichever file system it is for, so a call sees
 * the others as a whole or not at all. All threads share the descriptors, and the position of each:
 * two threads that read from one descriptor each get a part. fs/file.h is for who needs open files
 * of its own. Interrupt handlers must never call the VFS. */

struct thread;

#define VFS_NAME_MAX  255                       /* bytes in one name of a path, at most */
#define VFS_SIZE_MAX  0xFFFFFFFFu               /* bytes in one file, at most, as on FAT32 */
#define VFS_OPEN_MAX  64                        /* descriptors open at once */
#define VFS_MOUNT_MAX 8                         /* file systems mounted at once */

enum vfs_error {
    VFS_ERR_NOT_FOUND = -1,                     /* no file or directory has that name */
    VFS_ERR_EXISTS = -2,                        /* something has that name already */
    VFS_ERR_NOT_DIR = -3,                       /* a file where a directory has to be */
    VFS_ERR_IS_DIR = -4,                        /* a directory where a file has to be */
    VFS_ERR_NOT_EMPTY = -5,                     /* vfs_rmdir of a directory with entries */
    VFS_ERR_BUSY = -6,                          /* a mount point, the root, or open files */
    VFS_ERR_INTO_ITSELF = -7,                   /* a directory moved below itself */
    VFS_ERR_CROSS_FS = -8,                      /* vfs_rename to another file system */
    VFS_ERR_NAME = -9,                          /* the file system does not allow the name */
    VFS_ERR_NAME_TOO_LONG = -10,
    VFS_ERR_PATH = -11,                         /* the path does not start with '/' */
    VFS_ERR_INVALID = -12,                      /* an argument makes no sense */
    VFS_ERR_BAD_FD = -13,                       /* not an open descriptor */
    VFS_ERR_ACCESS = -14,                       /* not opened for reading, or for writing */
    VFS_ERR_TOO_MANY_OPEN = -15,                /* the descriptor table is full */
    VFS_ERR_TOO_MANY_MOUNTS = -16,              /* the mount table is full */
    VFS_ERR_TOO_BIG = -17,                      /* a write past VFS_SIZE_MAX */
    VFS_ERR_NO_MEMORY = -18,
    VFS_ERR_NO_SPACE = -19,                     /* the disk is full */
    VFS_ERR_READ_ONLY = -20,                    /* a write to a read-only file or file system */
    VFS_ERR_IO = -21,                           /* the disk failed */
    VFS_ERR_DAMAGED = -22,                      /* what is on the disk makes no sense */
    VFS_ERR_KEPT = -23,                         /* another thread needs it as it is: vfs_keep */
};

/* Words for a person, without a capital or a full stop, to put after the path:
 * "/notes.txt: no such file or directory". Never NULL. */
const char *vfs_error_text(int error);

enum vfs_type { VFS_FILE, VFS_DIR };

struct vfs_stat {
    enum vfs_type type;
    uint32_t size;                              /* bytes in a file; 0 for a directory */
};

/* One entry of a directory. With its name it takes 264 bytes: mind the 16 KiB stack. */
struct vfs_dirent {
    enum vfs_type type;
    uint32_t size;                              /* as in vfs_stat */
    char name[VFS_NAME_MAX + 1];
};

/* ---------- files ---------- */

/* How to open: VFS_READ, VFS_WRITE or both, and any of the others. */
#define VFS_READ      0x01
#define VFS_WRITE     0x02
#define VFS_CREATE    0x04                      /* make the file if there is none */
#define VFS_EXCLUSIVE 0x08                      /* with VFS_CREATE: fail if there is one */
#define VFS_TRUNCATE  0x10                      /* with VFS_WRITE: empty the file */
#define VFS_APPEND    0x20                      /* with VFS_WRITE: always write at the end */

/* Opens a file and returns its descriptor, 0 or more. A directory opens with VFS_READ alone,
 * for vfs_readdir. The descriptor stays with the file, not with its path: it goes on working
 * after the file was renamed, replaced or removed, and a removed file's contents go when its
 * last descriptor is closed and no call uses it any more. */
int vfs_open(const char *path, int flags);
/* Fails only if fd is not an open descriptor. Everything written is with the device already, so
 * closing cannot lose data and the result needs no check. It does not wait for a call that another
 * thread is making with fd: that goes on to its end, and the file stays open until then. */
int vfs_close(int fd);
/* Returns a second descriptor for the same open file: both share its position. */
int vfs_dup(int fd);

/* Reads len bytes, INT32_MAX at most, from the position and moves it. Returns how many. Fewer
 * than len, or 0, means the end of the file and nothing else: if a part cannot be read, the
 * call fails. */
int32_t vfs_read(int fd, void *buf, uint32_t len);
/* Writes len bytes at the position and moves it; a gap between the end of the file and the
 * position reads as zeros. Returns how many were written. Fewer than len means that memory or
 * space ran out on the way, or that the device failed: the file has just those bytes, and the
 * next call returns the error if it is still there. So only a result equal to len is a
 * complete write. */
int32_t vfs_write(int fd, const void *buf, uint32_t len);

enum vfs_whence { VFS_SEEK_START, VFS_SEEK_CURRENT, VFS_SEEK_END };

/* Moves the position to offset bytes from whence, also past the end of the file, and returns
 * the new position. A directory can only go back to its start: offset 0, VFS_SEEK_START. */
int64_t vfs_seek(int fd, int64_t offset, enum vfs_whence whence);
/* Cuts the file to size bytes, or extends it with zeros. The position stays. */
int vfs_truncate(int fd, uint32_t size);
int vfs_fstat(int fd, struct vfs_stat *out);

/* ---------- directories ---------- */

/* Reads the next entries of an open directory into out, which has room for max of them, at least
 * one. Returns how many it read, or 0 at the end. "." and ".." are not listed, and the order is the
 * file system's. An entry that is added, removed or renamed during a listing, between two calls,
 * may be in it or not, and a name twice, if its entry goes and another gets that name; every other
 * entry is in it once. What a call returns was all there at one moment. An error that comes after
 * some entries is returned by the next call.
 * Other threads wait for the file systems during a call, and the caller may wait for them before
 * each: so many entries at a time are quicker, but not a whole directory. */
int vfs_readdir(int fd, struct vfs_dirent *out, uint32_t max);

int vfs_stat(const char *path, struct vfs_stat *out);
int vfs_mkdir(const char *path);
/* Removes a file. */
int vfs_unlink(const char *path);
/* Removes an empty directory. One that is open lists no entries from then on; the root and a
 * mount point are VFS_ERR_BUSY. */
int vfs_rmdir(const char *path);
/* Gives a file or directory another path in the same file system. If both paths name files,
 * the file at to is replaced in one step, so a file can be saved under another name first and
 * then take the old one's place. Anything else at to is VFS_ERR_EXISTS. A directory takes its
 * contents along, mount points included, but cannot be a mount point itself. */
int vfs_rename(const char *from, const char *to);
/* vfs_rename_onto in fs/file.h does not replace a file that the caller does not know of. */

/* Do both paths lead to the same file or directory? Returns 1 or 0, or an error if one of them
 * leads nowhere. Only the file system can tell: "/a/../b" is "/b", and where letter case does
 * not matter so is "/B". */
int vfs_same(const char *a, const char *b);
/* Is the directory at path the one at dir, or anywhere below it, also in a file system mounted
 * there? Returns 1 or 0, or an error, such as VFS_ERR_NOT_DIR if one of them is a file. */
int vfs_is_inside(const char *path, const char *dir);
/* Is a file system, other than the one at "/", mounted on the directory at path or on one
 * somewhere below it? Returns 1 or 0, or an error. Ask before removing a whole tree. */
int vfs_has_mount(const char *path);

/* Keeps the file or directory at path as it is, with all that is in it, for a command that goes
 * through it in many calls. Until vfs_let_go only the thread owner can change something there, or
 * remove or rename it or a directory above it: for the others that is VFS_ERR_KEPT. Everybody can
 * go on reading. Who has a file open for writing already can go on writing, too.
 * One thread at a time can keep something, and two things at most: what it reads and what it makes
 * of that. VFS_ERR_KEPT if there is no place left. */
int vfs_keep(const char *path, const struct thread *owner);
/* Makes a new file or directory at path, which must not exist, and keeps it from the start: there
 * is no moment in which another thread could change it. It stays kept under a new name in the same
 * directory. */
int vfs_keep_new(const char *path, enum vfs_type type, const struct thread *owner);
/* Ends what vfs_keep and vfs_keep_new began for owner, if they did. */
void vfs_let_go(const struct thread *owner);

/* A number that is another one after every call that may have changed the tree: a name, a type, a
 * size or the contents of a file in it, or what is mounted. A window that shows a directory
 * compares it with the number from its last listing, and lists again only if they differ. */
uint32_t vfs_changes(void);
/* A number that goes up when a directory is renamed, or a file system mounted or unmounted. While
 * it stays, a path without ".." can only stop leading to a directory if that one is removed: it
 * is empty then, so no other path goes through it, and its own number moves (file_changes in
 * fs/file.h).
 *
 * vfs_changes, vfs_moves and file_changes do not wait for the lock of the file systems, which a
 * call of another thread can hold for long on a disk. That is right because each is one aligned
 * word, which one CPU reads whole, and because only equal or not equal counts. Read them before
 * looking at the files, not after: then a change during the look counts for the next one. */
uint32_t vfs_moves(void);

/* ---------- mounting ---------- */

struct filesystem;

/* Puts fs in the tree at path: "/" while nothing is mounted, then any directory that is not
 * the root of a mounted file system. What the directory holds is hidden until vfs_unmount.
 * If it fails, fs still belongs to the caller. */
int vfs_mount(const char *path, struct filesystem *fs);
/* Takes the file system mounted at path out of the tree and frees it. VFS_ERR_BUSY while it
 * has open files, also one that was closed during a call that still goes on, or another file system
 * is mounted in it. */
int vfs_unmount(const char *path);
/* Has every disk write out its own cache. All changes are with the disks already, so this matters
 * only if their power goes too. Returns 0 or the first error, after trying them all. */
int vfs_sync(void);
/* The same before the machine is switched off or starts again: waits until nobody is in the middle
 * of a change, and lets nobody begin another one. Afterwards the caller must not use a file any
 * more, and every other thread that does waits forever. */
int vfs_stop(void);

#endif
