#include <qwerty/sys.h>

/* int 0x80, as qwerty/abi.h describes it. No call has a fifth argument so far, for edi. "memory",
 * because the kernel reads and writes what the arguments point to. */
static int32_t call(enum sys_call number, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    int32_t result;
    __asm__ volatile ("int $0x80"
                      : "=a"(result)
                      : "a"(number), "b"(a), "c"(b), "d"(c), "S"(d)
                      : "memory");
    return result;
}

static uint32_t at(const void *p)
{
    return (uint32_t)p;
}

void sys_exit(int status)
{
    for (;;)
        call(SYS_EXIT, (uint32_t)status, 0, 0, 0);
}

int32_t sys_write(int handle, const void *buf, uint32_t len)
{
    return call(SYS_WRITE, (uint32_t)handle, at(buf), len, 0);
}

int32_t sys_read(int handle, void *buf, uint32_t len)
{
    return call(SYS_READ, (uint32_t)handle, at(buf), len, 0);
}

int sys_sleep(uint32_t milliseconds)
{
    return call(SYS_SLEEP, milliseconds, 0, 0, 0);
}

int sys_time(uint64_t *milliseconds)
{
    return call(SYS_TIME, at(milliseconds), 0, 0, 0);
}

int sys_date(struct sys_date *out)
{
    return call(SYS_DATE, at(out), 0, 0, 0);
}

int sys_spawn(const char *path, char *const argv[], char *const env[], const int32_t handles[3])
{
    return call(SYS_SPAWN, at(path), at(argv), at(env), at(handles));
}

int sys_wait(int handle, int32_t *status, uint32_t milliseconds)
{
    int32_t ignored;
    return call(SYS_WAIT, (uint32_t)handle, at(status ? status : &ignored), milliseconds, 0);
}

int sys_open(const char *path, int flags)
{
    return call(SYS_OPEN, at(path), (uint32_t)flags, 0, 0);
}

int sys_close(int handle)
{
    return call(SYS_CLOSE, (uint32_t)handle, 0, 0, 0);
}

int sys_seek(int handle, int64_t *offset, enum sys_whence whence)
{
    return call(SYS_SEEK, (uint32_t)handle, at(offset), whence, 0);
}

int sys_truncate(int handle, uint32_t size)
{
    return call(SYS_TRUNCATE, (uint32_t)handle, size, 0, 0);
}

int sys_stat(const char *path, struct sys_stat *out)
{
    return call(SYS_STAT, at(path), at(out), 0, 0);
}

int sys_fstat(int handle, struct sys_stat *out)
{
    return call(SYS_FSTAT, (uint32_t)handle, at(out), 0, 0);
}

int sys_readdir(int handle, struct sys_dirent *out, uint32_t max)
{
    return call(SYS_READDIR, (uint32_t)handle, at(out), max, 0);
}

int sys_mkdir(const char *path)
{
    return call(SYS_MKDIR, at(path), 0, 0, 0);
}

int sys_unlink(const char *path)
{
    return call(SYS_UNLINK, at(path), 0, 0, 0);
}

int sys_rmdir(const char *path)
{
    return call(SYS_RMDIR, at(path), 0, 0, 0);
}

int sys_rename(const char *from, const char *to)
{
    return call(SYS_RENAME, at(from), at(to), 0, 0);
}

int sys_same(const char *a, const char *b)
{
    return call(SYS_SAME, at(a), at(b), 0, 0);
}

int sys_chdir(const char *path)
{
    return call(SYS_CHDIR, at(path), 0, 0, 0);
}

int sys_getcwd(char *buf, uint32_t size)
{
    return call(SYS_GETCWD, at(buf), size, 0, 0);
}

int sys_map(uint32_t size, void **address)
{
    return call(SYS_MAP, size, at(address), 0, 0);
}

int sys_unmap(void *address, uint32_t size)
{
    return call(SYS_UNMAP, at(address), size, 0, 0);
}
