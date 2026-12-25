#include "detect.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Bound the work per prompt, including in deep trees or with huge manifests.
 * Never invoke git, a package manager, or anything from the current directory. */
enum { PATH_CAP = 512, MAX_PARENTS = 32, HEADER = 4096 };

static int join(char *out, const char *dir, const char *name) {
    int len = snprintf(out, PATH_CAP, "%s%s%s", dir, !strcmp(dir, "/") ? "" : "/", name);
    return len >= 0 && len < PATH_CAP;
}

/* lstat is checked before opening. Also check the descriptor to guard
 * against a file being replaced between the two operations. */
static int read_regular(const char *path, char *out, int cap) {
    struct stat st;
    if (lstat(path, &st) || !S_ISREG(st.st_mode)) return -1;
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0) return -1;
    int n = -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode))
        n = read(fd, out, cap - 1);
    close(fd);
    if (n < 0 || memchr(out, 0, n)) return -1;
    out[n] = 0;
    return n;
}

static int clean(const char *s, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = s[i];
        if (c < 32 || c == 127 || (c == 0xc2 && i + 1 < n &&
            (unsigned char)s[i + 1] >= 0x80 && (unsigned char)s[i + 1] <= 0x9f))
            return 0;
    }
    return 1;
}

static int git_line(const char *path, char *line) {
    int n = read_regular(path, line, PATH_CAP);
    if (n <= 0 || n == PATH_CAP - 1) return 0;
    while (n && (line[n-1] == '\r' || line[n-1] == '\n')) line[--n] = 0;
    return n && clean(line, n);
}

static void git_branch(star_info_t *info) {
    char dir[PATH_CAP], path[PATH_CAP], line[PATH_CAP];
    strcpy(dir, info->cwd);
    for (int depth = 0; depth < MAX_PARENTS; ++depth) {
        struct stat st;
        if (join(path, dir, ".git") && !lstat(path, &st)) {
            if (S_ISDIR(st.st_mode)) {
                if (!join(path, dir, ".git/HEAD")) return;
            } else {
                if (!git_line(path, line) || strncmp(line, "gitdir: ", 8) || !line[8])
                    return;
                const char *target = line + 8;
                if (*target != '/') {
                    if (!join(path, dir, target)) return;
                    strcpy(dir, path);
                    target = dir;
                }
                if (!join(path, target, "HEAD")) return;
            }
            if (!git_line(path, line)) return;
            const char prefix[] = "ref: refs/heads/";
            if (!strncmp(line, prefix, sizeof(prefix)-1)) {
                const char *name = line + sizeof(prefix)-1;
                if (strlen(name) < sizeof(info->branch)) strcpy(info->branch, name);
            } else {
                size_t len = strlen(line);
                if ((len == 40 || len == 64) &&
                    strspn(line, "0123456789abcdefABCDEF") == len)
                    memcpy(info->branch, line, 7);
            }
            return; /* Never borrow a parent branch inside a nested repo. */
        }
        if (!strcmp(dir, "/")) return;
        char *last = strrchr(dir, '/');
        if (!last) return;
        if (last == dir) ++last;
        *last = 0;
    }
}

static const char *space(const char *s) {
    return s + strspn(s, " \t\r\n");
}

static void field(star_info_t *info, const char *key, size_t k, const char *s, size_t n) {
    char *out;
    if (k == 4 && !strncmp(key, "name", k)) out = info->project;
    else if (k == 7 && !strncmp(key, "version", k)) out = info->version;
    else return;
    if (n && n < sizeof(info->project) && clean(s, n) && !memchr(s, '\\', n)) {
        memcpy(out, s, n);
        out[n] = 0;
    }
}

/* Read only direct, plain string properties of the root object. Skip
 * escaped strings, arrays and nested objects (notably dependencies). */
static void package_json(star_info_t *info, const char *s) {
    s = space(s);
    if (*s != '{') return;
    int depth = 1;
    const char *key = NULL;
    size_t k = 0;
    for (++s; *s && depth; ++s) {
        if (*s == '{' || *s == '[') ++depth;
        else if (*s == '}' || *s == ']') --depth;
        else if (*s == '"') {
            const char *start = ++s;
            while (*s && *s != '"') {
                if (*s == '\\' && s[1]) ++s;
                ++s;
            }
            if (!*s) return;
            if (depth == 1 && key) {
                field(info, key, k, start, s - start);
                key = NULL;
            } else if (depth == 1) {
                const char *next = space(s + 1);
                if (*next == ':' && *space(next + 1) == '"') {
                    key = start;
                    k = s - start;
                }
            }
        }
    }
}

/* A small manifest reader, not a general TOML parser. Skip computed
 * versions and dependency tables; go.mod supplies a module name only. */
static void manifest(star_info_t *info, char *data, const char *section) {
    int active = 0;
    while (data && *data) {
        char *next = strchr(data, '\n');
        if (next) *next++ = 0;
        const char *s = space(data);
        data = next;
        if (!section) {
            if (!strncmp(s, "module", 6) && (s[6] == ' ' || s[6] == '\t')) {
                s = space(s + 6);
                field(info, "name", 4, s, strcspn(s, " \t\r"));
                return;
            }
        } else if (*s == '[') {
            active = !strncmp(s, section, strlen(section)) ||
                     (!strcmp(section, "[project]") && !strncmp(s, "[tool.poetry]", 13));
        } else if (active) {
            size_t k = strcspn(s, " =\t");
            const char *p = space(s + k);
            if (*p != '=') continue;
            p = space(p + 1);
            if (*p != '"' && *p != '\'') continue;
            const char *end = strchr(p + 1, *p);
            if (end) field(info, s, k, p + 1, end - p - 1);
        }
    }
}

void star_detect(star_info_t *info) {
    static const struct { const char *file, *language, *section; } files[] = {
        {"package.json", "nodejs", NULL},
        {"Cargo.toml", "rust", "[package]"},
        {"pyproject.toml", "python", "[project]"},
        {"go.mod", "go", NULL}
    };
    memset(info, 0, sizeof(*info));
    if (!getcwd(info->cwd, sizeof(info->cwd)) || info->cwd[0] != '/' ||
        !clean(info->cwd, strlen(info->cwd))) {
        info->cwd[0] = 0;
        return;
    }
    git_branch(info);
    char path[PATH_CAP], data[HEADER+1];
    for (size_t i = 0; i < sizeof(files)/sizeof(files[0]); ++i) {
        if (!join(path, info->cwd, files[i].file)) continue;
        int n = read_regular(path, data, sizeof(data));
        if (n < 0) continue;
        strcpy(info->language, files[i].language);
        if (i == 0) package_json(info, data);
        else manifest(info, data, files[i].section);
        return;
    }
}
