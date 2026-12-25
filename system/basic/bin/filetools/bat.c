/* Streaming code viewer. Keep escapes from the input out of interactive terminals. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include "reader.h"

static int color, numbered, paging;
static unsigned page_rows = 22;

static void style(const char *s) {
    if (color) fputs(s, stdout);
}

static void emit(unsigned char c) {
    if (c == '\t' || (c >= 32 && c != 127)) putchar(c);
    else if (c != '\r') putchar('?');
}

static int keyword(const char *word) {
    static const char *words[] = {
        "if","then","else","elif","fi","for","do","done","while","case","switch",
        "break","continue","return","int","char","float","double","const","static",
        "struct","void","long","unsigned","typedef","enum","class","public","private",
        "import","from","def","end","module","async","await","function","let","var",
        "fn","pub","use","export","true","false","null","nil","None","True","False"
    };
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
        if (!strcmp(word, words[i])) return 1;
    return 0;
}

static void render(FILE *file, int c) {
    int quote = 0, escape = 0, comment = 0;
    while (c != EOF && c != '\n') {
        if (comment) emit(c);
        else if (quote) {
            emit(c);
            if (escape) escape = 0;
            else if (c == '\\') escape = 1;
            else if (c == quote) { quote = 0; style("\033[0m"); }
        } else if (c == '"' || c == '\'') {
            quote = c;
            style("\033[32m");
            emit(c);
        } else if (c == '#' || c == '/') {
            int ch = next_byte(file);
            if (c == '#' || ch == '/') {
                comment = 1;
                style("\033[36m");
            }
            emit(c);
            c = ch;
            continue;
        } else if (isalnum(c) || c == '_') {
            char word[64];
            size_t n = 0;
            do {
                word[n++] = (char)c;
                c = next_byte(file);
            } while ((isalnum(c) || c == '_') && n < sizeof word - 1);
            word[n] = 0;
            if (isdigit((unsigned char)*word)) style("\033[33m");
            else if (keyword(word)) style("\033[35m");
            fputs(word, stdout);
            style("\033[0m");
            continue;
        } else emit(c);
        c = next_byte(file);
    }
    style("\033[0m");
    putchar('\n');
}

static int next_page(void) {
    struct termios old;
    int saved = tcgetattr(0, &old) == 0;
    if (saved) {
        struct termios raw = old;
        raw.c_lflag &= ~(ICANON | ECHO | ISIG);
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &raw);
    }
    fputs("-- More (q to quit) --", stdout);
    fflush(stdout);
    unsigned char key;
    int ok = read(0, &key, 1) == 1 && key != 'q' && key != 3 && key != 27;
    if (saved) tcsetattr(0, TCSANOW, &old);
    fputs("\r\033[K", stdout);
    return ok;
}

int main(int argc, char **argv) {
    color = numbered = isatty(1);
    if (getenv("NO_COLOR")) color = 0;
    paging = isatty(1) && isatty(0);
    struct winsize ws;
    if (paging && ioctl(1, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 2)
        page_rows = ws.ws_row - 1;
    int i = 1;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
        if (!strcmp(argv[i], "--")) { i++; break; }
        if (!strcmp(argv[i], "-n")) numbered = 1;
        else if (!strcmp(argv[i], "--color=always")) color = 1;
        else if (!strcmp(argv[i], "--color=never")) color = 0;
        else if (!strcmp(argv[i], "--paging=never")) paging = 0;
        else if (!strcmp(argv[i], "-p")) numbered = color = paging = 0;
        else {
            puts("Usage: bat [-n | -p] [--color=always|never] [--paging=never] [file ...]");
            return strcmp(argv[i], "--help") ? 2 : 0;
        }
    }
    int rc = 0;
    do {
        const char *name = i == argc ? "-" : argv[i];
        FILE *file = !strcmp(name, "-") ? stdin : fopen(name, "r");
        if (!file) { fprintf(stderr, "bat: cannot read %s\n", name); rc = 1; continue; }
        unsigned line = 0;
        reset_reader();
        int c;
        while ((c = next_byte(file)) != EOF) {
            if (file != stdin && paging && line && line % page_rows == 0 && !next_page()) {
                fclose(file);
                return rc;
            }
            line++;
            if (numbered) printf("%5u | ", line);
            render(file, c);
        }
        if (ferror(file)) rc = 1;
        if (file != stdin) fclose(file);
    } while (++i < argc);
    return rc;
}
