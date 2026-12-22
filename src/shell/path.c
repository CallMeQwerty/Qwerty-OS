#include "shell/path.h"
#include "fs/path.h"
#include "fs/vfs.h"
#include "lib/kstring.h"

#include <stdint.h>

static struct path cwd = { .len = 1, .size = SHORT_PATH, .first = "/" };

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
