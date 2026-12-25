#include <stdio.h>
#include <string.h>

static const struct { const char *names, *examples; } pages[] = {
    {"ff fzf", "Fuzzy file picker with preview\n  ff\n  Ctrl-R   Search shell history"},
    {"cd zoxide", "Change directory or jump by visit history\n  cd /home\n  cd ~\n  cd hom"},
    {"try", "Manage dated experiments in ~/Work/tries\n  try\n  try parser"},
    {"rg", "Search file contents recursively\n  rg Controller app/\n  rg -in hello .\n  rg -F a.b path"},
    {"fd", "Find names recursively\n  fd person.rb\n  fd person.rb / -H"},
    {"ls eza lt lsa lta", "List files\n  ls -lh\n  lsa   Include hidden files\n  lt    Two levels\n  lta   Tree with hidden files"},
    {"bat", "View code with syntax colors and paging\n  bat main.c\n  bat -n --paging=never main.c"},
    {"yt-dlp", "Download a video\n  yt-dlp URL"},
    {"tldr", "Show short examples\n  tldr ls\n  tldr --list"},
    {"tar", "Archive examples (requires tar)\n  tar -cf archive.tar folder\n  tar -tf archive.tar\n  tar -xf archive.tar"},
    {"grep", "Filter text\n  grep -in error log.txt\n  grep -r TODO src"},
    {"find", "Locate files\n  find . -name main.c"},
    {"cat head more wc", "Read or count text\n  cat file\n  head file\n  more file\n  wc -l file"},
    {"mkdir cp mv rm", "Manage files\n  mkdir demo\n  cp main.c demo/copy.c\n  mv demo/copy.c demo/test.c\n  rm demo/test.c"},
    {"ps top", "Inspect processes\n  ps\n  top"},
    {"df sysinfo uname", "Inspect system resources\n  df\n  sysinfo\n  uname"},
    {"vi", "Edit text\n  vi main.c\n  i    Insert\n  Esc then :wq    Save and quit"}
};

int main(int argc, char **argv) {
    int list = argc == 1 || !strcmp(argv[1], "--list") || !strcmp(argv[1], "--help");
    if (list) puts("Usage: tldr COMMAND\nAvailable pages:");
    for (size_t i = 0; i < sizeof pages / sizeof *pages; i++) {
        const char *s = pages[i].names;
        if (list) { puts(s); continue; }
        while (*s) {
            const char *end = strchr(s, ' ');
            size_t len = end ? (size_t)(end - s) : strlen(s);
            if (strlen(argv[1]) == len && !strncmp(argv[1], s, len)) {
                puts(pages[i].examples);
                return 0;
            }
            if (!end) break;
            s = end + 1;
        }
    }
    if (list) return 0;
    fprintf(stderr, "tldr: no offline page for %s (see tldr --list)\n", argv[1]);
    return 1;
}
