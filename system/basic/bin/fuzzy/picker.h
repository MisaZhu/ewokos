#ifndef EW_PICKER_H
#define EW_PICKER_H
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <poll.h>
#include <termios.h>

/* Candidates stay in input order for ties (history is newest first). */
typedef struct {
    const char *text;
    int score, order;
} choice_t;

static unsigned fold_ascii(unsigned c) {
    return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

static int match_score(const char *text, const char *query) {
    int score = 0, run = 0;
    for(int i = 0; *query; ++i) {
        if(!text[i]) return -1;
        if(fold_ascii((unsigned char)text[i]) != fold_ascii((unsigned char)*query)) {
            run = 0;
            continue;
        }
        ++query;
        score += (run ? 6 : 1) + (!i || text[i-1] == '/' ? 10 : 0);
        run = 1;
    }
    return score;
}

static int compare_choices(const void *a, const void *b) {
    const choice_t *x = a, *y = b;
    return x->score == y->score ? x->order - y->order : y->score - x->score;
}

static int rank_choices(choice_t *items, int count, const char *query) {
    for(int i = 0; i < count; i++)
        items[i].score = match_score(items[i].text, query);
    qsort(items, count, sizeof(*items), compare_choices);
    while(count && items[count-1].score < 0) count--;
    return count;
}

#include "../../libc/libewoksys/ewoksys/include/ewoksys/terminal_cells.h"

/* Clip before styling. Use the same cell policy as the graphical PTY and
 * discard escape characters, encoded controls and invalid UTF-8. */
static int clip_text(char out[512], const char *s, int width) {
    int used = 0;
    while(*s && *s != '\n' && used < 508) {
        unsigned char c = *s;
        if(c < 0xc2 || c > 0xf4) {
            if(width < 1) break;
            out[used++] = c >= 32 && c < 127 ? c : ' ';
            --width;
            ++s;
            continue;
        }
        int n = c < 224 ? 2 : c < 240 ? 3 : 4;
        uint32_t u = c & (127u >> n);
        int i = 1;
        for(; i < n && (s[i]&192) == 128; ++i)
            u = (u << 6) | (s[i]&63);
        if(i != n) break;
        if(u < 160 || (n == 3 && u < 0x800) || (n == 4 && u < 0x10000) ||
           (u >= 0xd800 && u <= 0xdfff) || u > 0x10ffff) {
            s += n;
            continue;
        }
        int cells = terminal_cell_width(u);
        if(width < cells) break;
        memcpy(out + used, s, n);
        used += n;
        s += n;
        width -= cells;
    }
    out[used] = 0;
    return used;
}

static void picker_print(const char *s, int width) {
    char line[512];
    int bytes = clip_text(line, s, width);
    if(bytes) fwrite(line, 1, bytes, stderr);
}

static int token_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

/* Small line-local lexer. Only our own fixed SGR sequences reach the PTY. */
static void preview_print(const char *s, int width) {
    static const char *const keywords[] = {
        "if","for","while","else","return","break","continue","class","import",
        "def","function","const","let","var","int","char","void","static","struct"
    };
    char line[512];
    int n = clip_text(line, s, width);
    int plain = 0;
    for(int i=0; i<n;) {
        int start = i;
        const char *style = NULL;
        if(line[i]=='#' || (line[i]=='/' && line[i+1]=='/')) {
            style = "\033[32m";
            i = n;
        } else if(line[i]=='"' || line[i]==39) {
            style = "\033[33m";
            char quote = line[i++];
            while(i<n) {
                char c = line[i++];
                if(c==quote) break;
                if(c=='\\' && i<n) ++i;
            }
        } else if(token_char(line[i])) {
            while(token_char(line[i])) ++i;
            for(size_t j=0; j<sizeof(keywords)/sizeof(*keywords); ++j) {
                if(strlen(keywords[j]) == (size_t)(i-start) &&
                   !memcmp(line+start, keywords[j], i-start)) {
                    style = "\033[36m";
                    break;
                }
            }
        } else ++i;
        if(!style) continue;
        if(start > plain) fwrite(line+plain, 1, start-plain, stderr);
        fputs(style, stderr);
        fwrite(line+start, 1, i-start, stderr);
        fputs("\033[0m", stderr);
        plain = i;
    }
    if(plain < n) fwrite(line+plain, 1, n-plain, stderr);
}

static int picker_byte(void) {
    unsigned char c;
    while(1) {
        int n = read(0, &c, 1);
        if(n == 1) return c;
        if(!n || (errno != EINTR && errno != EAGAIN)) return -1;
        usleep(10000);
    }
}

static const char *pick(choice_t *items, int count, const char *label, int preview) {
    if(!count) return NULL;
    char query[128] = {0};
    int active = 0, len = 0;
    const char *result = NULL;
    struct winsize ws = {0};
    ioctl(0, TIOCGWINSZ, &ws);
    struct termios saved;
    int restore = 0;
    if(tcgetattr(0, &saved) == 0) {
        struct termios raw = saved;
        cfmakeraw(&raw);
        restore = tcsetattr(0, TCSANOW, &raw) == 0;
    }
    int cols = ws.ws_col >= 16 ? ws.ws_col : 72;
    int rows = ws.ws_row > 3 ? ws.ws_row-2 : 10;
    if(rows > 20) rows = 20;
    if(cols > 160) cols = 160;
    int split = preview && cols >= 38 ? cols/2 : cols;
    fputs("\033[?1049h", stderr);
    for(;;) {
        int matches = rank_choices(items, count, query);
        int start = active / rows * rows;
        fprintf(stderr, "\033[2J\033[H\033[36m%s %d/%d\033[0m  ", label, matches, count);
        if(cols >= 54) fputs("Up/Down  Enter select  Esc cancel", stderr);
        FILE *file = matches && split < cols ? fopen(items[active].text, "r") : NULL;
        for(int row = 0; row < rows; ++row) {
            int i = start + row;
            fprintf(stderr, "\033[%d;1H", row+2);
            if(i < matches) {
                fputs(i == active ? "\033[7m> " : "  ", stderr);
                picker_print(items[i].text, split-3);
                fputs("\033[0m", stderr);
            }
            if(file) {
                char line[256];
                if(fgets(line, sizeof(line), file)) {
                    fprintf(stderr, "\033[%d;%dH| ", row+2, split);
                    preview_print(line, cols-split-2);
                }
            }
        }
        if(file) fclose(file);
        fprintf(stderr, "\033[%d;1H> ", rows+2);
        picker_print(query, cols-3);
        fflush(stderr);
        int c = picker_byte();
        if(c == 27) {
            /* An arrow arrives in one PTY write. A lone ESC cancels. */
            unsigned char next;
            struct pollfd pfd = {.fd=0, .events=POLLIN};
            if(poll(&pfd, 1, 40) <= 0 || read(0, &next, 1) != 1 || (next != '[' && next != 'O')) break;
            c = picker_byte();
            if(c == 'A') c = 5;
            else if(c == 'B') c = 24;
            else continue;
        }
        if(c < 0 || c == 3 || c == 7) break;
        if(c == '\r' || c == '\n') {
            if(matches) result = items[active].text;
            break;
        }
        if(c == 5 || c == 16) {
            if(active) --active;
        } else if(c == 24 || c == 14 || c == 18 || c == 9) {
            if(matches) active = (active+1)%matches;
        } else if(c == 8 || c == 127) {
            if(len) {
                do { --len; } while(len && (query[len]&192) == 128);
                query[len] = 0;
                active = 0;
            }
        } else if(c >= 32 && len < (int)sizeof(query)-1) {
            query[len++] = c;
            query[len] = 0;
            active = 0;
        }
    }
    fputs("\033[?1049l", stderr);
    fflush(stderr);
    if(restore) tcsetattr(0, TCSANOW, &saved);
    return result;
}
#endif
