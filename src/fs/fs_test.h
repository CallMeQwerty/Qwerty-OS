#ifndef QWERTY_FS_FS_TEST_H
#define QWERTY_FS_FS_TEST_H

#include <stdint.h>

/* The tests of the virtual file system and the RAM file system. */

/* A quick check at boot, before the root file system is mounted: mounts file systems of its
 * own, takes every call through its main cases and unmounts them again, so it leaves nothing
 * in the tree, and checks that the heap is as it was. Returns NULL if every check passed, else
 * what failed; then its file systems may still be mounted. */
const char *fs_self_test(void);

/* The long test behind the shell's fstest command (fs/fs_stress.c), in file systems of its own
 * mounted at /fstest: many files in one directory, deep directories, small appends, every
 * allocation failing in turn, and the given number of random calls checked against a model.
 * Prints what it did and "fstest: passed", or what failed. Returns 0 if it passed. */
int fs_stress_test(uint32_t operations);

/* fstest /disk: what of that suits a disk, in the directory /disk/fstest, which it makes and
 * removes. The rest of the disk stays as it is. If a check fails, the directory stays, and has
 * to be removed before the test can run again. */
int fs_disk_test(uint32_t operations);

/* fstest oom: fills two files until memory runs out, checks that nothing is lost and that what
 * was there can still be read, overwritten and removed, and that all memory comes back. Meant
 * for a small -m. Returns 0 if it passed. */
int fs_oom_test(void);

/* fstest files: prints every directory in the tree, and for every file the same line as the
 * POSIX cksum command: the CRC, the size and the path. So a test can compare the files with
 * those on another system. Returns 0, or -1 if something could not be read. */
int fs_list_files(void);

#endif
