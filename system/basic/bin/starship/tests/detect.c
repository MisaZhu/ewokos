/* Host only. From system/basic/bin/starship:
 * cc -Wall -Wextra -Werror detect.c tests/detect.c -o /tmp/star-detect && /tmp/star-detect
 */
#include "../detect.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_file(const char *path, const char *contents) {
    FILE *f = fopen(path, "w");
    assert(f && fputs(contents, f) >= 0 && !fclose(f));
}

static void check(const char *branch, const char *lang, const char *project, const char *version) {
    star_info_t info;
    char path[512];
    star_detect(&info);
    assert(getcwd(path, sizeof(path)) && !strcmp(info.cwd, path));
    assert(!strcmp(info.branch, branch));
    assert(!strcmp(info.language, lang));
    assert(!strcmp(info.project, project));
    assert(!strcmp(info.version, version));
}

int main(void) {
    char dir[] = "/tmp/ew-star-test.XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    assert(!mkdir(".git", 0700) && !mkdir("sub", 0700));
    write_file(".git/HEAD", "ref: refs/heads/feature/wayland\n");
    write_file("package.json", "{\"dependencies\":{\"name\":\"other\",\"version\":\"bad\"},"
               "\"keywords\":[\"foo\"],\"name\":\"@scope/test\",\"version\":\"1.0.0\"}");
    check("feature/wayland", "nodejs", "@scope/test", "1.0.0");
    assert(!chdir("sub"));
    check("feature/wayland", "", "", "");
    write_file(".git", "gitdir: ../.git\n");
    write_file("../.git/HEAD", "abcdef0123456789abcdef0123456789abcdef01\n");
    write_file("Cargo.toml", "[package]\nname='crate'\nversion = \"0.2\"\n[dependencies]\nname=\"wrong\"");
    check("abcdef0", "rust", "crate", "0.2");
    assert(!unlink("Cargo.toml"));
    write_file("../.git/HEAD", "ref: refs/heads/bad\033[2J\n");
    write_file("pyproject.toml", "[tool.poetry]\nname = \"abc\"\nversion = \"0.3\"\n");
    check("", "python", "abc", "0.3");
    assert(!unlink("pyproject.toml"));
    write_file("go.mod", "module foo.org/test\ngo 1.21\n");
    check("", "go", "foo.org/test", "");
    assert(!unlink("go.mod") && !unlink(".git"));
    assert(!mkfifo("package.json", 0600) && !mkfifo(".git", 0600));
    check("", "", "", "");
    assert(!unlink("package.json"));
    write_file("package.json", "{\"name\":\"evil\033[31m\",\"version\":\"2\"}");
    check("", "nodejs", "", "2");
    assert(!unlink("package.json") && !unlink(".git") && !chdir(".."));
    assert(!unlink(".git/HEAD") && !unlink("package.json") && !rmdir(".git") && !rmdir("sub"));
    assert(!chdir("/") && !rmdir(dir));
    puts("starship detection: OK");
    return 0;
}
