/* fd and rg share a bounded recursive walker and the system POSIX ERE engine. */
#include <ctype.h>
#include <dirent.h>
#include <regex.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "reader.h"

static const char *tool = SEARCH_NAMES ? "fd" : "rg";
static regex_t re;
static int hidden, matched, failed, files_only, numbers, insensitive, fixed, color;
static const char *pattern;
static char path[512]; /* EwokOS FS_FULL_NAME_MAX */

static void error_at(const char *msg) {
    fprintf(stderr, "%s: %s: %s\n", tool, path, msg);
    failed = 1;
}

static int matches(const char *s) {
    if (!fixed) return regexec(&re, s, 0, NULL, 0) == 0;
    if (!insensitive) return strstr(s, pattern) != NULL;
    do {
        size_t i = 0;
        while (pattern[i] && s[i] &&
               tolower((unsigned char)s[i]) == tolower((unsigned char)pattern[i])) i++;
        if (!pattern[i]) return 1;
    } while (*s++);
    return 0;
}

static void print_path(void) {
    const char *name = !strncmp(path, "./", 2) ? path + 2 : path;
    if (color) printf("\033[36m%s\033[0m", name);
    else fputs(name, stdout);
}

static void scan(FILE *file) {
    reset_reader();
    size_t cap = 1024, n = 0;
    char *line = malloc(cap);
    unsigned number = 1;
    if (!line) { error_at("out of memory"); return; }
    for (;;) {
        int ch = next_byte(file);
        if (ch == 0 || (ch == EOF && n == 0)) break;
        if (ch == '\n' || ch == EOF) {
            line[n] = 0;
            if (matches(line)) {
                matched = 1;
                print_path();
                if (files_only) { putchar('\n'); break; }
                if (numbers) printf(":%u", number);
                printf(":%s\n", line);
            }
            if (ch == EOF) break;
            n = 0;
            number++;
            continue;
        }
        if (n + 1 == cap) {
            if (cap >= 1024 * 1024) { error_at("line exceeds 1 MiB"); break; }
            char *next = realloc(line, cap * 2);
            if (!next) { error_at("out of memory"); break; }
            cap *= 2;
            line = next;
        }
        line[n++] = (char)ch;
    }
    if (ferror(file)) error_at("read failed");
    free(line);
}

static void walk(unsigned depth) {
    struct stat st;
    if (lstat(path, &st)) { error_at("cannot stat"); return; }
    if (!S_ISDIR(st.st_mode)) {
        if (!SEARCH_NAMES && S_ISREG(st.st_mode)) {
            FILE *file = fopen(path, "r");
            if (!file) { error_at("cannot open"); return; }
            scan(file);
            fclose(file);
        } else if (!depth) error_at(SEARCH_NAMES ? "expected directory" : "expected regular file");
        return;
    }
    if (depth >= 48) { error_at("directory depth limit"); return; }
    DIR *dir = opendir(path);
    if (!dir) { error_at("cannot read directory"); return; }
    size_t end = strlen(path);
    struct dirent *de;
    while ((de = readdir(dir))) {
        const char *name = de->d_name;
        if (*name == '.' && (!hidden || !strcmp(name, ".") || !strcmp(name, ".."))) continue;
        size_t pos = end + (path[end - 1] != '/');
        if (pos + strlen(name) >= sizeof path) { error_at("path too long"); continue; }
        if (pos > end) path[end] = '/';
        strcpy(path + pos, name);
        if (SEARCH_NAMES && matches(name)) {
            matched = 1;
            print_path();
            putchar('\n');
        }
        walk(depth + 1);
        path[end] = 0;
    }
    closedir(dir);
}

static int usage(int rc) {
    fprintf(rc ? stderr : stdout, "Usage: %s [-HiF%s] [--hidden] %s [path ...]\n"
            "  POSIX extended regex, -H hidden, -i ignore case, -F literal%s\n",
            tool, SEARCH_NAMES ? "" : "nl", SEARCH_NAMES ? "[pattern]" : "pattern",
            SEARCH_NAMES ? "" : ", -n line numbers, -l matching files only");
    return rc;
}

int main(int argc, char **argv) {
    int paths = 0, options = 1;
    numbers = color = isatty(1);
    if (getenv("NO_COLOR")) color = 0;
    for (int i = 1; i < argc; i++) {
        char *arg = argv[i];
        if (options && arg[0] == '-' && arg[1]) {
            if (!strcmp(arg, "--")) { options = 0; continue; }
            if (!strcmp(arg, "--help")) return usage(0);
            if (!strcmp(arg, "--hidden")) { hidden = 1; continue; }
            for (char *p = arg + 1; *p; p++) {
                if (*p == 'H') hidden = 1;
                else if (*p == 'i') insensitive = 1;
                else if (*p == 'F') fixed = 1;
                else if (*p == 'l' && !SEARCH_NAMES) files_only = 1;
                else if (*p == 'n' && !SEARCH_NAMES) numbers = 1;
                else return usage(2);
            }
        } else if (!pattern) pattern = arg;
        else argv[paths++] = arg;
    }
    if (!pattern && !SEARCH_NAMES) return usage(2);
    if (!pattern) pattern = ".";
    if (!fixed && regcomp(&re, pattern, REG_EXTENDED | REG_NOSUB | (insensitive ? REG_ICASE : 0))) {
        fprintf(stderr, "%s: invalid pattern\n", tool);
        return 2;
    }
    if (!paths) argv[paths++] = ".";
    for (int i = 0; i < paths; i++) {
        if (!*argv[i] || strlen(argv[i]) >= sizeof path) { failed = 1; continue; }
        strcpy(path, argv[i]);
        if (!SEARCH_NAMES && !strcmp(path, "-")) scan(stdin);
        else walk(0);
    }
    if (!fixed) regfree(&re);
    return failed ? 2 : (SEARCH_NAMES || matched ? 0 : 1);
}
