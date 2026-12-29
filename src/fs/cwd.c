#include "fs/cwd.h"
#include "fs/path.h"
#include "fs/vfs.h"
#include "lib/kstring.h"

#include <stdint.h>

int cwd_resolve(struct path *cwd, struct path *p, const char *path)
{
    path_init(p);
    if (!*path)
        return VFS_ERR_NOT_FOUND;               /* not the current directory: think of rm "" */
    if (*path == '/')
        return path_append(p, path, strlen(path));
    int r = path_append(p, path_text(cwd), cwd->len);
    return r == 0 ? path_add(p, path) : r;
}

void cwd_set(struct path *cwd, struct path *p)
{
    path_normalize(p);
    path_free(cwd);
    if (p->len < SHORT_PATH) {
        memcpy(cwd->first, path_text(p), p->len + 1);
        cwd->len = p->len;
        path_free(p);
    } else {
        *cwd = *p;
        path_init(p);
    }
}

int cwd_change(struct path *cwd, const char *path)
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
        cwd_set(cwd, &p);
    path_free(&p);
    return r;
}
