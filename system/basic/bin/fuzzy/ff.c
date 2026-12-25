#include <dirent.h>
#include <sys/stat.h>
#include "picker.h"

enum { MAX_FILES = 8192, MAX_DEPTH = 32 };
static choice_t files[MAX_FILES];
static int total, hidden, limited;

static void add(const char *name) {
    if(total >= MAX_FILES) { limited = 1; return; }
    char *s = strdup(name);
    if(!s) { limited = 1; return; }
    files[total] = (choice_t){s, 0, total};
    ++total;
}

static void scan(const char *dir, int depth) {
    if(depth >= MAX_DEPTH) { limited = 1; return; }
    DIR *d = opendir(dir);
    if(!d) return;
    struct dirent *e;
    while((e = readdir(d))) {
        if(total >= MAX_FILES) { limited = 1; break; }
        const char *name = e->d_name;
        if(!strcmp(name, ".") || !strcmp(name, "..") || (!hidden && *name == '.')) continue;
        char path[512];
        int n = depth ? snprintf(path, sizeof(path), "%s/%s", dir, name)
                      : snprintf(path, sizeof(path), "%s", name);
        if(n < 0 || n >= (int)sizeof(path)) { limited = 1; continue; }
        struct stat st;
        if(lstat(path, &st)) continue;
        if(S_ISDIR(st.st_mode)) scan(path, depth+1);
        if(S_ISREG(st.st_mode)) add(path);
    }
    closedir(d);
}

int main(int argc, char **argv) {
    const char *filter = NULL;
    const char *base = strrchr(argv[0], '/');
    int pipe_mode = !strcmp(base ? base+1 : argv[0], "fzf") && !isatty(0);
    for(int i = 1; i < argc; ++i) {
        if(!strcmp(argv[i], "-H")) hidden = 1;
        else if((!strcmp(argv[i], "-f") || !strcmp(argv[i], "--filter")) && i+1 < argc)
            filter = argv[++i];
        else if(!strcmp(argv[i], "--help") || filter || *argv[i] == '-') {
            puts("Usage: ff [-H] [query] | fzf [-f query]\nType to filter, arrows to move, Enter to print, Ctrl-G to cancel.");
            return strcmp(argv[i], "--help") ? 2 : 0;
        } else filter = argv[i];
    }
    if(pipe_mode) {
        char buf[1024];
        while(fgets(buf, sizeof(buf), stdin)) {
            buf[strcspn(buf, "\r\n")] = 0;
            if(*buf) add(buf);
        }
    } else scan(".", 0);
    if(limited) fputs("ff: candidate limit reached, results incomplete\n", stderr);
    int found = 0;
    if(filter || !isatty(0) || !isatty(2)) {
        found = rank_choices(files, total, filter ? filter : "");
        for(int i = 0; i < found; ++i) puts(files[i].text);
    } else {
        const char *s = pick(files, total, "Files", 1);
        if(s) { puts(s); found = 1; }
    }
    for(int i = 0; i < total; ++i) free((void*)files[i].text);
    return !found;
}
