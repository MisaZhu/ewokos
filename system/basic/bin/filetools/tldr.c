#include <stdio.h>
#include <string.h>

/* One page per command. Examples are text only and never executed. */
static const struct { const char *name, *examples; } pages[] = {
    {"ff", "Pick a file with a preview\n  ff\n  ff -H main"},
    {"fzf", "Filter lines from a pipe\n  ls -1 | fzf\n  ls -1 | fzf -f main"},
    {"cd", "Change directory or jump by visit history\n  cd /home\n  cd ~\n  cd hom"},
    {"zoxide", "Directory jumping is built into cd\n  cd /home\n  cd ~\n  cd hom"},
    {"try", "Manage dated experiments in ~/Work/tries\n  try\n  try parser"},
    {"rg", "Search file contents recursively\n  rg Controller app/\n  rg -in hello .\n  rg -F a.b path"},
    {"fd", "Find names recursively\n  fd person.rb\n  fd person.rb / -H"},
    {"ls", "List entries and sizes\n  ls -lh\n  ls -a /home"},
    {"eza", "List with file type icons or a two-level tree\n  eza --icons\n  eza --tree"},
    {"lt", "Show two directory levels\n  lt\n  lt /home"},
    {"lsa", "Include hidden files\n  lsa\n  lsa -lh"},
    {"lta", "Show two levels including hidden files\n  lta\n  lta /home"},
    {"bat", "View code with syntax colors and paging\n  bat main.c\n  bat -n --paging=never main.c"},
    {"yt-dlp", "Download a direct video or supported YouTube stream\n  yt-dlp https://example.org/demo.mp4"},
    {"tldr", "Show short examples\n  tldr ls\n  tldr --list"},
    {"tar", "Archive examples (requires tar)\n  tar -cf archive.tar folder\n  tar -tf archive.tar\n  tar -xf archive.tar"},
    {"shell", "Run a command, pipe output or redirect files\n  shell -c pwd\n  ps | grep shell\n  echo hello > greeting.txt\n  wc -c < greeting.txt\n  Ctrl-R   Search history"},
    {"grep", "Filter matching lines\n  grep -in error log.txt\n  grep -r TODO src"},
    {"find", "Locate files by name\n  find . -name main.c"},
    {"cat", "Read or concatenate text\n  cat hello.txt\n  cat first.txt second.txt > combined.txt"},
    {"head", "Read the start of a file\n  head log.txt\n  head -n 5 log.txt"},
    {"more", "Page through text\n  more log.txt\n  Space    Next page\n  q        Quit"},
    {"wc", "Count lines or bytes\n  wc -l main.c\n  wc -c image.png"},
    {"mkdir", "Create directories\n  mkdir demo\n  mkdir -p demo/src"},
    {"cp", "Copy a file\n  cp main.c demo/copy.c"},
    {"mv", "Rename or move a file\n  mv demo/copy.c demo/test.c"},
    {"rm", "Remove a file\n  rm demo/test.c"},
    {"ps", "List processes or filter by name\n  ps\n  ps | grep ewwayd"},
    {"top", "Monitor processes\n  top\n  top -d 2"},
    {"df", "Inspect mounted file system usage\n  df"},
    {"sysinfo", "Inspect system resources\n  sysinfo\n  sysinfo -j"},
    {"uname", "Display system identity\n  uname\n  uname -a"},
    {"pwd", "Print the current directory\n  pwd"},
    {"date", "Show local date, time and timezone\n  date"},
    {"whoami", "Show the session user name\n  whoami"},
    {"echo", "Write a string\n  echo hello\n  echo hello > greeting.txt"},
    {"clear", "Clear the terminal\n  clear"},
    {"chmod", "Set octal file permissions\n  chmod 600 private.txt\n  chmod 755 bin/dev"},
    {"kill", "Terminate a process by ID. Check the PID with ps first\n  kill PID"},
    {"sleep", "Pause for whole seconds\n  sleep 2"},
    {"file", "Identify file types\n  file /bin/ls\n  file image.png"},
    {"dump", "Read stdin as hexadecimal and text\n  dump < image.png\n  echo hello | dump"},
    {"md5sum", "Print or verify file checksums\n  md5sum notes.txt > sums.txt\n  md5sum -c sums.txt"},
    {"elfinfo", "Inspect an executable header\n  elfinfo /bin/ls"},
    {"ipconfig", "Show network configuration\n  ipconfig\n  ipconfig /dev/net0"},
    {"ping", "Check IPv4 connectivity\n  ping 127.0.0.1"},
    {"host", "Resolve a domain name\n  host example.org"},
    {"vi", "Edit text\n  vi main.c\n  i    Insert\n  Esc then :wq    Save and quit"}
};

int main(int argc, char **argv) {
    int list = argc == 1 || !strcmp(argv[1], "--list") || !strcmp(argv[1], "--help");
    if (list) puts("Usage: tldr COMMAND\nAvailable pages:");
    for (size_t i = 0; i < sizeof pages / sizeof *pages; i++) {
        if (list) puts(pages[i].name);
        else if (!strcmp(argv[1], pages[i].name)) {
            puts(pages[i].examples);
            return 0;
        }
    }
    if (list) return 0;
    fprintf(stderr, "tldr: no offline page for %s (see tldr --list)\n", argv[1]);
    return 1;
}
