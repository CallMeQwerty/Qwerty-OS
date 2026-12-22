#include "shell/path.h"
#include "fs/vfs.h"
#include "kernel/heap.h"
#include "lib/kstring.h"

#include <stddef.h>
#include <stdint.h>

static struct path cwd = { .len = 1, .size = SHORT_PATH, .first = "/" };

char *path_text(struct path *p)
{
    return p->heap ? p->heap : p->first;
}

void path_init(struct path *p)
{
    p->heap = NULL;
    p->len = 0;
    p->size = SHORT_PATH;
    p->first[0] = '\0';
}

void path_free(struct path *p)
{
    kfree(p->heap);
    path_init(p);
}

int path_append(struct path *p, const char *s, uint32_t len)
{
    if (p->len + len + 1 > p->size) {
        uint32_t size = (p->len + len + 1) * 2;
        char *heap = kmalloc(size);
        if (!heap)
            return VFS_ERR_NO_MEMORY;
        memcpy(heap, path_text(p), p->len);
        kfree(p->heap);
        p->heap = heap;
        p->size = size;
    }
    memcpy(path_text(p) + p->len, s, len);
    p->len += len;
    path_text(p)[p->len] = '\0';
    return 0;
}

int path_copy(struct path *p, struct path *from)
{
    path_init(p);
    return path_append(p, path_text(from), from->len);
}

int path_add(struct path *p, const char *name)
{
    uint32_t len = p->len;
    int r = 0;
    if (len == 0 || path_text(p)[len - 1] != '/')
        r = path_append(p, "/", 1);
    if (r == 0)
        r = path_append(p, name, strlen(name));
    if (r != 0)
        path_text(p)[p->len = len] = '\0';
    return r;
}

const char *path_cut(struct path *p)
{
    char *s = path_text(p);
    while (s[--p->len] != '/')
        ;
    s[p->len] = '\0';
    return s + p->len + 1;
}

void path_strip_slashes(struct path *p)
{
    while (p->len > 1 && path_text(p)[p->len - 1] == '/')
        path_text(p)[--p->len] = '\0';
}

void path_normalize(struct path *p)
{
    char *s = path_text(p);
    uint32_t out = 0;                           /* s[0..out) is done; no slash at its end */
    for (uint32_t i = 0, len; s[i]; i += len) {
        while (s[i] == '/')
            i++;
        for (len = 0; s[i + len] && s[i + len] != '/';)
            len++;
        if (len == 0 || (len == 1 && s[i] == '.'))
            continue;
        if (len == 2 && s[i] == '.' && s[i + 1] == '.') {
            while (out > 0 && s[--out] != '/')
                ;
            continue;
        }
        s[out++] = '/';
        memmove(s + out, s + i, len);
        out += len;
    }
    if (out == 0)
        s[out++] = '/';
    s[out] = '\0';
    p->len = out;
}

int path_resolve(struct path *p, const char *typed)
{
    path_init(p);
    if (!*typed)
        return VFS_ERR_NOT_FOUND;               /* not the current directory: think of rm "" */
    int r = 0;
    if (*typed != '/')
        r = path_append(p, path_text(&cwd), cwd.len);
    if (r == 0)
        r = *typed == '/' ? path_append(p, typed, strlen(typed)) : path_add(p, typed);
    return r;
}

void path_set_cwd(struct path *p)
{
    path_normalize(p);
    path_free(&cwd);
    if (p->len < SHORT_PATH) {
        memcpy(cwd.first, path_text(p), p->len + 1);
        cwd.len = p->len;
        path_free(p);
    } else {
        cwd = *p;
        path_init(p);
    }
}

const char *path_cwd(void)
{
    return path_text(&cwd);
}

int path_chdir(const char *path)
{
    struct path p;
    struct vfs_stat st;
    path_init(&p);
    int r = path_append(&p, path, strlen(path));
    if (r == 0)
        r = vfs_stat(path, &st);
    if (r == 0 && st.type != VFS_DIR)
        r = VFS_ERR_NOT_DIR;
    if (r == 0)
        path_set_cwd(&p);
    path_free(&p);
    return r;
}
