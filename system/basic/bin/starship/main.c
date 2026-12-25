#include "prompt.h"
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

static void usage(FILE *stream) {
    fputs("Usage: starship prompt [--status CODE] [--cmd-duration MS] [--terminal-width COLS]\n"
          "       starship init ewok | --version | --help\n"
          "Enabled in graphical EwokOS shells. Use export EW_STARSHIP=0 to disable.\n"
          "Configuration: ~/.config/starship.toml or STARSHIP_CONFIG.\n", stream);
}

/* Parse untrusted CLI values without accepting negatives, partial numbers
 * or arithmetic overflow on either 32-bit or 64-bit targets. */
static int number(const char *s, unsigned long limit, unsigned long *out) {
    unsigned long value = 0;
    if(!*s) return 0;
    while(*s) {
        if(*s < '0' || *s > '9') return 0;
        unsigned digit = *s++ - '0';
        if(value > (limit - digit) / 10) return 0;
        value = 10 * value + digit;
    }
    *out = value;
    return 1;
}

static int option(const char *key, size_t len, const char *name) {
    return len == strlen(name) && !strncmp(key, name, len);
}

int main(int argc, char **argv) {
    if(argc == 1 || (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h") ||
                                     !strcmp(argv[1], "help")))) {
        usage(stdout);
        return 0;
    }
    if(argc == 2 && (!strcmp(argv[1], "--version") || !strcmp(argv[1], "-V"))) {
        puts("starship (EwokOS compatible) 1.0");
        return 0;
    }
    if(argc == 3 && !strcmp(argv[1], "init") && !strcmp(argv[2], "ewok")) {
        puts("export EW_STARSHIP=1");
        return 0;
    }
    if(strcmp(argv[1], "prompt")) goto invalid;
    unsigned long status = 0, duration = 0, width = 0;
    for(int i = 2; i < argc; ++i) {
        const char *key = argv[i];
        if(!strcmp(key, "--help") || !strcmp(key, "-h")) {
            usage(stdout);
            return 0;
        }
        const char *eq = strchr(key, '=');
        size_t len = eq ? (size_t)(eq - key) : strlen(key);
        if(!eq && ++i == argc) goto invalid;
        const char *value = eq ? eq + 1 : argv[i];
        if(option(key, len, "--status")) {
            if(!number(value, INT_MAX, &status)) goto invalid;
        } else if(option(key, len, "--cmd-duration")) {
            if(!number(value, ULONG_MAX, &duration)) goto invalid;
        } else if(option(key, len, "--terminal-width")) {
            if(!number(value, 65535, &width) || !width) goto invalid;
        } else goto invalid;
    }
    if(!width) {
        struct winsize ws = {0};
        ioctl(1, TIOCGWINSZ, &ws);
        width = ws.ws_col ? ws.ws_col : 80;
    }
    static char buf[4096];
    int n = star_prompt(buf, sizeof(buf), (int)status, duration, (int)width);
    if(n <= 0 || n > (int)sizeof(buf)) return 1;
    if(fwrite(buf, 1, n, stdout) != (size_t)n) return 1;
    /* An interactive preview should end before the shell's next prompt.
     * Pipes and files receive the exact bytes returned by the renderer. */
    if(buf[n-1] != '\n' && isatty(1) && fputs("\r\n", stdout) == EOF) return 1;
    return fflush(stdout) != 0;
invalid:
    usage(stderr);
    return 2;
}
