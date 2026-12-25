#include "prompt.h"
#include "detect.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum module { Directory, Branch, Language, Package, Duration, Break, Character, Count };
static const char *const names[Count] = {
    "directory", "git_branch", "language", "package", "cmd_duration", "line_break", "character"
};
struct module_config {
    const char *style, *symbol;
    int disabled;
};
struct config {
    struct module_config modules[Count];
    const char *format, *home, *prefix, *success, *error;
    int depth, threshold, newline;
};

static const struct config defaults = {
    .modules = {
        [Directory] = {"bold bright-cyan", "", 0},
        [Branch] = {"bold bright-purple", "git:", 0},
        [Language] = {"bold bright-blue", "", 0},
        [Package] = {"bold bright-yellow", "", 0},
        [Duration] = {"yellow", "took ", 0},
    },
    .format = "$all", .home = "~", .prefix = ".../", .depth = 3, .threshold = 2000,
    .success = "[>](bold bright-green)", .error = "[>](bold bright-red)"
};

static int module_id(const char *name) {
    for (int i = 0; i < Count; ++i)
        if (!strcmp(name, names[i])) return i;
    return -1;
}

static char *trim(char *s) {
    s += strspn(s, " \t\r");
    size_t n = strlen(s);
    while (n && strchr(" \t\r", s[n-1])) s[--n] = 0;
    return s;
}

static int number(const char *s, int fallback) {
    int n = 0;
    if (!*s) return fallback;
    for (; *s; ++s) {
        if (*s < '0' || *s > '9' || n > 10000000) return fallback;
        n = n*10 + *s - '0';
    }
    return n;
}

/* Only read the supported scalar keys. Strings point into the config buffer
 * for the lifetime of one render. A '#' in a quoted color is literal. */
static void parse(struct config *cfg, char *buf) {
    int id = Count; /* root table */
    char *save;
    for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char *key = trim(line);
        if (*key == '[') {
            char *end = strchr(key, ']');
            id = -1;
            if (end) {
                *end = 0;
                id = module_id(trim(key+1));
            }
            continue;
        }
        char *eq = strchr(key, '=');
        if (!eq || id < 0 || *key == '#') continue;
        *eq = 0;
        key = trim(key);
        char *v = trim(eq+1);
        int quoted = *v == '"' || *v == '\'';
        if (quoted) {
            char quote = *v++;
            char *end = strchr(v, quote);
            if (!end) continue;
            *end++ = 0;
            end = trim(end);
            if (*end && *end != '#') continue;
        } else {
            v[strcspn(v, "#")] = 0;
            v = trim(v);
        }
        if (id == Count) {
            if (quoted && !strcmp(key,"format")) cfg->format = v;
            if (!quoted && !strcmp(key,"add_newline")) cfg->newline = !strcmp(v,"true");
            continue;
        }
        struct module_config *m = &cfg->modules[id];
        if (!quoted) {
            if (!strcmp(key,"disabled")) m->disabled = !strcmp(v,"true");
            if (id == Directory && !strcmp(key,"truncation_length")) cfg->depth = number(v,cfg->depth);
            if (id == Duration && !strcmp(key,"min_time")) cfg->threshold = number(v,cfg->threshold);
        } else if (!strcmp(key,"style")) m->style = v;
        else if (!strcmp(key,"symbol")) m->symbol = v;
        else if (id == Directory && !strcmp(key,"home_symbol")) cfg->home = v;
        else if (id == Directory && !strcmp(key,"truncation_symbol")) cfg->prefix = v;
        else if (id == Character && !strcmp(key,"success_symbol")) cfg->success = v;
        else if (id == Character && !strcmp(key,"error_symbol")) cfg->error = v;
    }
}

static char *settings(const char *home) {
    char path[640];
    const char *file = getenv("STARSHIP_CONFIG");
    if (!file || !*file) {
        if (!home || !*home || strlen(home) > 512) return NULL;
        snprintf(path, sizeof(path), "%s/.config/starship.toml", home);
        file = path;
    }
    struct stat st;
    if (stat(file, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > 16384)
        return NULL;
    int fd = open(file, O_RDONLY|O_NONBLOCK);
    if (fd < 0) return NULL;
    int size = (int)st.st_size;
    char *buf = NULL;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode)) buf = malloc(size+1);
    if (buf) {
        int n = 0;
        while (n < size) {
            int got = read(fd, buf+n, size-n);
            if (got <= 0) break;
            n += got;
        }
        buf[n] = 0;
        if (n != size || (int)strlen(buf) != n) { free(buf); buf = NULL; }
    }
    close(fd);
    return buf;
}

/* Only the renderer can issue control sequences. Sanitize all other sources,
 * including directory names, branch refs, manifests and configuration. */
struct output {
    char *out;
    int cap, len, width, used, failed;
};

static void append(struct output *o, const char *s, int n) {
    if (n >= o->cap-o->len) { o->failed = 1; return; }
    memcpy(o->out+o->len, s, n);
    o->len += n;
}

static void emit(struct output *o, const char *s) {
    append(o, s, strlen(s));
}

static void newline(struct output *o) {
    emit(o, "\r\n");
    o->used = 0;
}

/* Invalid UTF-8 never reaches the next prompt. Reserve two columns for
 * non-ASCII glyphs so clipped text also fits a CJK grid. */
static void text(struct output *o, const char *s) {
    const unsigned char *p = (const unsigned char *)s;
    while (*p && !o->failed) {
        int c = *p, n = c < 128 ? 1 : c < 194 || c > 244 ? 0 : c < 224 ? 2 : c < 240 ? 3 : 4;
        for (int j=1; j<n; ++j) if ((p[j]&192) != 128) n=0;
        if (!n || c<32 || c==127 || (c==194 && p[1]<160) ||
            (c==224 && p[1]<160) || (c==237 && p[1]>=160) ||
            (c==240 && p[1]<144) || (c==244 && p[1]>=144)) {
            if (o->used >= o->width) return;
            emit(o,"?");
            ++o->used;
            ++p;
            continue;
        }
        int cells = n==1 ? 1 : 2;
        if (o->used+cells > o->width) return;
        append(o, (const char *)p, n);
        o->used += cells;
        p += n;
    }
}

static int hex(char ch) {
    if (ch >= '0' && ch <= '9') return ch-'0';
    if (ch >= 'A' && ch <= 'F') return ch-'A'+10;
    if (ch >= 'a' && ch <= 'f') return ch-'a'+10;
    return -1;
}

static void style(struct output *o, const char *spec) {
    static const char *const colors[] = {
        "black","red","green","yellow","blue","purple","cyan","white"
    };
    if (!spec || strlen(spec) >= 96) return;
    char buf[96], code[32], *save;
    strcpy(buf,spec);
    for (char *w=strtok_r(buf," ",&save); w; w=strtok_r(NULL," ",&save)) {
        int sgr = 0;
        if (!strcmp(w,"bold")) sgr=1;
        else if (!strcmp(w,"underline")) sgr=4;
        else if (!strcmp(w,"italic")) sgr=3;
        else if (*w=='#' && strlen(w)==7) {
            int rgb=0, i;
            for (i=1; i<7 && hex(w[i])>=0; ++i) rgb = rgb*16 + hex(w[i]);
            if (i!=7) continue;
            snprintf(code,sizeof(code),"\033[38;2;%d;%d;%dm",rgb>>16,(rgb>>8)&255,rgb&255);
            emit(o,code);
        } else {
            int bright = !strncmp(w,"bright-",7);
            if (bright) w+=7;
            if (!strcmp(w,"magenta")) w="purple";
            for (int i=0; i<8; ++i)
                if (!strcmp(w,colors[i])) sgr = (bright ? 90 : 30) + i;
        }
        if (sgr) {
            snprintf(code,sizeof(code),"\033[%dm",sgr);
            emit(o,code);
        }
    }
}

static void directory(struct output *o, const char *path, const char *home, const struct config *cfg) {
    size_t h = home ? strlen(home) : 0;
    const char *prefix = "";
    if (h && !strncmp(path,home,h) && (!path[h] || path[h]=='/')) {
        prefix = cfg->home;
        path += h;
    }
    int depth = cfg->depth;
    if (depth) {
        for (const char *p=path+strlen(path); p>path;) {
            if (*--p=='/' && !--depth) {
                if (p!=path || *prefix) {
                    prefix=cfg->prefix;
                    path=p+1;
                }
                break;
            }
        }
    }
    /* Prefer the last part of a long directory over wrapping the input. */
    int room = o->width-o->used;
    int size = strlen(path);
    if (size > room && room>4) {
        prefix="...";
        path += size-(room-3);
        while (((unsigned char)*path&192)==128) ++path;
    }
    text(o,prefix);
    text(o,path);
}

static void character(struct output *o, const char *value, const char *base, int status) {
    char buf[160];
    if (strlen(value)>=sizeof(buf)) value=">";
    strcpy(buf,value);
    char *end = strstr(buf,"](");
    if (*buf=='[' && end && buf[strlen(buf)-1]==')') {
        buf[strlen(buf)-1]=0;
        *end=0;
        base=end+2;
        value=buf+1;
    }
    style(o, base ? base : (status ? "bold bright-red" : "bold bright-green"));
    text(o,value);
}

struct context {
    struct config cfg;
    star_info_t info;
    const char *home;
    int status;
    unsigned long ms;
};

static void render_module(struct output *o, const struct context *c, int id) {
    const struct module_config *m = &c->cfg.modules[id];
    const star_info_t *info = &c->info;
    if (m->disabled || o->failed) return;
    if (id == Break) { newline(o); return; }
    if (o->used >= o->width) return;
    if ((id==Branch && !*info->branch) || (id==Language && !*info->language) ||
        (id==Package && !*info->project && !*info->version) ||
        (id==Duration && c->ms < (unsigned long)c->cfg.threshold)) return;
    if (id==Character) {
        character(o,c->status ? c->cfg.error : c->cfg.success,m->style,c->status);
    } else {
        style(o,m->style);
        text(o,m->symbol);
        if (id==Directory) directory(o,info->cwd,c->home,&c->cfg);
        else if (id==Branch) text(o,info->branch);
        else if (id==Language) text(o,info->language);
        else if (id==Package) {
            text(o,info->project);
            if (*info->version) {
                if (*info->project) text(o," ");
                if (info->version[0]!='v') text(o,"v");
                text(o,info->version);
            }
        } else if (id==Duration) {
            char duration[48];
            if (c->ms<1000) snprintf(duration,sizeof(duration),"%lums",c->ms);
            else if (c->ms<60000) snprintf(duration,sizeof(duration),"%lu.%lus",c->ms/1000,(c->ms/100)%10);
            else snprintf(duration,sizeof(duration),"%lum%lus",c->ms/60000,(c->ms/1000)%60);
            text(o,duration);
        }
    }
    emit(o,"\033[0m");
    text(o," ");
}

static void render(struct output *o, const struct context *c) {
    if (c->cfg.newline) newline(o);
    const char *p = c->cfg.format;
    while (*p && !o->failed) {
        if (*p=='$') {
            char name[32];
            ++p;
            int braced=*p=='{';
            if (braced) ++p;
            size_t n=strspn(p,"abcdefghijklmnopqrstuvwxyz0123456789_");
            if (n<sizeof(name)) {
                memcpy(name,p,n);
                name[n]=0;
                if (!strcmp(name,"all")) {
                    for (int i=0; i<Count; ++i) render_module(o,c,i);
                } else {
                    int id=module_id(name);
                    if (id>=0) render_module(o,c,id);
                }
            }
            p+=n;
            if (braced && *p=='}') ++p;
        } else if (p[0]=='\\' && p[1]=='n') {
            newline(o);
            p+=2;
        } else {
            char literal[128];
            int n=0;
            while (*p && *p!='$' && !(p[0]=='\\' && p[1]=='n') && n<(int)sizeof(literal)-1)
                literal[n++]=*p++;
            literal[n]=0;
            text(o,literal);
        }
    }
}

int star_prompt(char *out, int cap, int status, unsigned long duration_ms, int cols) {
    if (!out || cap<2) return -1;
    out[0]=0;
    struct context ctx = {.cfg=defaults,.home=getenv("HOME"),.status=status,.ms=duration_ms};
    star_detect(&ctx.info);
    if (!*ctx.info.cwd) return -1;
    char *buf=settings(ctx.home);
    if (buf) parse(&ctx.cfg, buf);
    struct output o = {.out=out,.cap=cap,.width=cols>2 ? cols-1 : 1};
    render(&o,&ctx);
    free(buf);
    if (o.failed || !o.len) { out[0]=0; return -1; }
    out[o.len]=0;
    return o.len;
}
