#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char *cwd;
static const char *expected;

static char *mock_getcwd(char *buf, size_t size) {
    if (!cwd) {
        errno = EIO;
        return NULL;
    }
    assert(strlen(cwd) < size);
    return strcpy(buf, cwd);
}

#define getcwd mock_getcwd
#define realpath ewok_realpath
#include "../src/stdlib/realpath.c"

int vfs_get_by_name(const char *path, fsinfo_t *info) {
    (void)info;
    assert(expected && strcmp(path, expected) == 0);
    return strcmp(path, "/missing") == 0 ? -1 : 0;
}

static void check(const char *path, const char *want) {
    char out[PATH_MAX];
    expected = want;
    assert(ewok_realpath(path, out) == out && !strcmp(out, want));
    char *allocated = ewok_realpath(path, NULL);
    assert(allocated && !strcmp(allocated, want));
    free(allocated);
}

int main(void) {
    cwd = "/home/misa/q18test";
    check("hello.js", "/home/misa/q18test/hello.js");
    check("./lib/../hello.js", "/home/misa/q18test/hello.js");
    check(".", cwd);
    check("..", "/home/misa");
    check("../..", "/home");
    check("../../../../test", "/test");
    cwd = "/home//user/../misa/./";
    check("dir/..", "/home/misa");
    cwd = "/";
    check("./hello.js", "/hello.js");
    check("..", "/");
    cwd = NULL;
    check("//home//user/../", "/home");
    check("/a/..", "/");
    expected = "/missing";
    assert(!ewok_realpath("/missing", NULL) && errno == ENOENT);
    expected = NULL;
    assert(!ewok_realpath(".", NULL) && errno == EIO);
    assert(!ewok_realpath("", NULL) && errno == EINVAL);
    char path[PATH_MAX + 1];
    memset(path, 'x', sizeof(path));
    path[0] = '/';
    path[PATH_MAX] = 0;
    assert(!ewok_realpath(path, NULL) && errno == ENAMETOOLONG);
    path[FS_FULL_NAME_MAX + 1] = 0;
    assert(!ewok_realpath(path, NULL) && errno == ENAMETOOLONG);
    path[FS_FULL_NAME_MAX] = 0;
    check(path, path);
    return 0;
}
