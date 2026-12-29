#include "shell/path.h"
#include "fs/cwd.h"
#include "fs/path.h"

static struct path cwd = { .len = 1, .size = SHORT_PATH, .first = "/" };

int path_resolve(struct path *p, const char *typed)
{
    return cwd_resolve(&cwd, p, typed);
}

const char *path_cwd(void)
{
    return path_text(&cwd);
}

int path_chdir(const char *path)
{
    return cwd_change(&cwd, path);
}

void path_set_cwd(struct path *p)
{
    cwd_set(&cwd, p);
}
