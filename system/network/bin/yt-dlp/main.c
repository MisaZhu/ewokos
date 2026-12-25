/* Small EwokOS video downloader. Streams files without buffering whole videos.
 * Only public, directly addressed progressive video streams are supported. */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#ifdef __ewokos__
#include <wolfssl/ssl.h>
#else
#include <netdb.h>
#endif

#define CAP 16384
#define PAGE_MAX (4 * 1024 * 1024)
#define LIMIT 2147483647u

typedef struct {
    int tls, port;
    char host[256], authority[264], path[CAP];
} url_t;

static int parse(const char *s, url_t *u) {
    if (strlen(s) >= CAP || strpbrk(s, "\\ \t\r\n")) return -1;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
        if (*p < 32 || *p == 127) return -1;
    if (!strncmp(s, "https://", 8)) u->tls = 1;
    else if (!strncmp(s, "http://", 7)) u->tls = 0;
    else return -1;
    s += 7 + u->tls;
    const char *end = strpbrk(s, "/?#");
    if (!end) end = s + strlen(s);
    size_t n = end - s;
    if (!n || n >= sizeof u->authority) return -1;
    memcpy(u->authority, s, n);
    u->authority[n] = 0;
    const char *colon = strchr(u->authority, ':');
    u->port = u->tls ? 443 : 80;
    if (colon) {
        n = colon - u->authority;
        if (!colon[1] || strlen(colon+1) > 5) return -1;
        for (const char *p = colon+1; *p; p++) if (!isdigit((unsigned char)*p)) return -1;
        u->port = atoi(colon+1);
        if (u->port < 1 || u->port > 65535) return -1;
    }
    if (!n || n >= sizeof u->host) return -1;
    for (size_t i = 0; i < n; ++i) {
        unsigned char c = s[i];
        if (!isalnum(c) && c != '.' && c != '-') return -1;
        u->host[i] = tolower(c);
    }
    u->host[n] = 0;
    snprintf(u->path, CAP, "%s%s", *end=='/' ? "" : "/", end);
    char *hash = strchr(u->path, '#');
    if (hash) *hash = 0;
    return 0;
}

static int domain(const char *host, const char *name) {
    size_t h = strlen(host), n = strlen(name);
    return h >= n && (!strcmp(host+h-n, name)) && (h == n || host[h-n-1] == '.');
}

#ifdef __ewokos__
static WOLFSSL_CTX *ctx;
static WOLFSSL *tls;

/* wolfSSL is built with NO_FILESYSTEM. Read each PEM separately so
 * unsupported certificate types do not prevent loading other roots. */
static int trust(void) {
    static char pem[8192];
    char line[128];
    FILE *file = fopen("/etc/yt-dlp.pem", "r");
    if (!file) return -1;
    size_t used = 0;
    int count = 0;
    while (fgets(line, sizeof line, file)) {
        if (!strncmp(line, "-----BEGIN CERTIFICATE-----", 27)) used = 0;
        else if (!used) continue;
        size_t len = strlen(line);
        if (len >= sizeof pem - used) { used = 0; continue; }
        memcpy(pem+used, line, len);
        used += len;
        if (!strncmp(line, "-----END CERTIFICATE-----", 25)) {
            if (wolfSSL_CTX_load_verify_buffer(ctx, (unsigned char *)pem, used,
                                              WOLFSSL_FILETYPE_PEM) == WOLFSSL_SUCCESS)
                ++count;
            used = 0;
        }
    }
    fclose(file);
    return count ? 0 : -1;
}
#endif

static int sock = -1;
static void disconnect(void) {
#ifdef __ewokos__
    if (tls) wolfSSL_free(tls);
    tls = NULL;
#endif
    if (sock >= 0) close(sock);
    sock = -1;
}

static int start(const url_t *u) {
    struct sockaddr_in sa = {0};
    sa.sin_family = AF_INET;
    sa.sin_port = htons(u->port);
    if (inet_pton(AF_INET, u->host, &sa.sin_addr) != 1) {
        struct hostent *h = gethostbyname(u->host);
        if (!h || !h->h_addr_list || !h->h_addr_list[0]) return -1;
        memcpy(&sa.sin_addr, h->h_addr_list[0], sizeof sa.sin_addr);
    }
    sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock < 0 || connect(sock, (struct sockaddr *)&sa, sizeof sa) < 0) return -1;
    if (!u->tls) return 0;
#ifdef __ewokos__
    if (!ctx) {
        if (wolfSSL_Init() != WOLFSSL_SUCCESS) return -1;
        ctx = wolfSSL_CTX_new(wolfSSLv23_client_method());
        if (!ctx || trust()) return -1;
        wolfSSL_CTX_set_verify(ctx, WOLFSSL_VERIFY_PEER, NULL);
    }
    tls = wolfSSL_new(ctx);
    if (tls && wolfSSL_set_fd(tls, sock) == WOLFSSL_SUCCESS &&
        wolfSSL_UseSNI(tls, WOLFSSL_SNI_HOST_NAME, u->host, strlen(u->host)) == WOLFSSL_SUCCESS &&
        wolfSSL_check_domain_name(tls, u->host) == WOLFSSL_SUCCESS &&
        wolfSSL_connect(tls) == WOLFSSL_SUCCESS) return 0;
#endif
    return -1;
}

static char buf[8192];
static int pos, avail;
static int fill(void) {
    pos = 0;
#ifdef __ewokos__
    if (tls) avail = wolfSSL_read(tls, buf, sizeof buf);
    else
#endif
        avail = recv(sock, buf, sizeof buf, 0);
    return avail;
}

static int request(const url_t *u) {
    static char req[CAP+512];
    pos = avail = 0;
    if (start(u)) return -1;
    int size = snprintf(req, sizeof req,
        "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Mozilla/5.0 (EwokOS)\r\n"
        "Accept-Encoding: identity\r\nConnection: close\r\n\r\n", u->path, u->authority);
    if (size <= 0 || (size_t)size >= sizeof req) return -1;
    for (int sent = 0; sent < size;) {
        int n;
#ifdef __ewokos__
        if (tls) n = wolfSSL_write(tls, req+sent, size-sent);
        else
#endif
            n = send(sock, req+sent, size-sent, 0);
        if (n <= 0) return -1;
        sent += n;
    }
    return 0;
}

static char line[CAP];
static int readline_http(void) {
    for (int i = 0; i < CAP; i++) {
        if (pos >= avail && fill() <= 0) return -1;
        char c = buf[pos++];
        if (!c) return -1;
        if (c == '\n') {
            line[i && line[i-1] == '\r' ? i-1 : i] = 0;
            return 0;
        }
        line[i] = c;
    }
    return -1;
}

static int number(const char *s, int base) {
    if (!isxdigit((unsigned char)*s)) return -1;
    char *end;
    unsigned long v = strtoul(s, &end, base);
    return (v > LIMIT || end == s || (*end && !(base==16 && *end==';'))) ? -1 : (int)v;
}

static char location[CAP], mime[128];
static int length, chunks;
static int headers(const url_t *u) {
    if (request(u) || readline_http() || strncmp(line, "HTTP/1.", 7) ||
        strlen(line) < 12 || line[8]!=' ') return -1;
    line[12] = 0;
    int code = number(line+9, 10);
    length = -1;
    chunks = 0;
    *location = *mime = 0;
    for (int i = 0; i < 256; i++) {
        if (readline_http()) return -1;
        if (!*line) return code;
        char *s = strchr(line, ':');
        if (!s) return -1;
        *s++ = 0;
        while (*s == ' ' || *s == '\t') ++s;
        if (!strcasecmp(line, "Content-Length")) {
            if (length >= 0 || (length = number(s, 10)) < 0) return -1;
        } else if (!strcasecmp(line, "Transfer-Encoding")) {
            if (strcasecmp(s, "chunked")) return -1;
            chunks = 1;
        } else if (!strcasecmp(line, "Location")) strcpy(location, s);
        else if (!strcasecmp(line, "Content-Type")) {
            char *semi = strchr(s, ';');
            if (semi) *semi = 0;
            if (strlen(s) < sizeof mime) strcpy(mime, s);
        } else if (!strcasecmp(line, "Content-Encoding") && strcasecmp(s, "identity")) return -1;
    }
    return -1;
}

static char *page;
static unsigned total;
static int body(int fd) {
    total = 0;
    int remain = length;
    if (chunks && length >= 0) return -1;
    for (;;) {
        if (chunks) {
            if (readline_http() || (remain = number(line, 16)) < 0) return -1;
            if (!remain) {
                for (int i = 0; i < 128; ++i) {
                    if (readline_http()) return -1;
                    if (!*line) return total ? 0 : -1;
                }
                return -1;
            }
        }
        while (remain != 0) {
            if (pos >= avail && fill() <= 0)
                return remain < 0 && !avail && total ? 0 : -1;
            int n = avail-pos;
            if (remain > 0 && n > remain) n = remain;
            if (total > LIMIT - n) return -1;
            if (fd < 0) {
                if (total + n > PAGE_MAX) return -1;
                memcpy(page+total, buf+pos, n);
            } else {
                for (int written = 0; written < n;) {
                    int w = write(fd, buf+pos+written, n-written);
                    if (w <= 0) return -1;
                    written += w;
                }
            }
            pos += n;
            total += n;
            if (remain > 0) remain -= n;
        }
        if (!chunks) return total ? 0 : -1;
        if (readline_http() || *line) return -1;
    }
}

/* Read only direct URLs from the player progressive formats array.
 * Never interpret JavaScript, signatureCipher, or adaptive-only tracks. */
static const char *field(const char *obj, const char *key) {
    const char *s = strstr(obj, key);
    if (!s) return NULL;
    s += strlen(key);
    while (isspace((unsigned char)*s)) ++s;
    if (*s != ':') return NULL;
    ++s;
    while (isspace((unsigned char)*s)) ++s;
    return s;
}

static int extract(char *html, char *out) {
    char *data = strstr(html, "\"streamingData\"");
    if (!data) return -1;
    const char *array = field(data, "\"formats\"");
    if (!array || *array != '[') return -1;
    int best = -1;
    char *obj = NULL;
    int depth = 0, quoted = 0;
    for (char *s = (char *)array+1; *s; ++s) {
        if (quoted && *s == '\\' && s[1]) { ++s; continue; }
        if (*s == '"') { quoted = !quoted; continue; }
        if (quoted) continue;
        if (*s == ']' && !depth) break;
        if (*s == '{' && ++depth == 1) obj = s+1;
        if (*s != '}' || !depth || --depth) continue;
        *s = 0;
        const char *url = field(obj, "\"url\"");
        const char *height = field(obj, "\"height\"");
        int score = height ? atoi(height) : 0;
        if (!url || *url++ != '"' || score <= best) continue;
        static char tmp[CAP];
        size_t i = 0;
        while (*url && *url != '"' && i < CAP-1) {
            if (!strncmp(url, "\\u0026", 6)) { tmp[i++] = '&'; url += 6; }
            else if (!strncmp(url, "\\/", 2)) { tmp[i++] = '/'; url += 2; }
            else tmp[i++] = *url++;
        }
        tmp[i] = 0;
        static url_t stream;
        if (*url != '"' || parse(tmp, &stream) || !stream.tls ||
            !domain(stream.host, "googlevideo.com")) continue;
        strcpy(out, tmp);
        best = score;
    }
    return best >= 0 ? 0 : -1;
}

static const char *extension(const url_t *u) {
    static const char *const exts[] = {"mp4","webm","mov","mkv","avi","ogv","m4v",NULL};
    if (!strcasecmp(mime,"video/quicktime")) return "mov";
    if (!strcasecmp(mime,"video/x-matroska")) return "mkv";
    if (!strcasecmp(mime,"video/x-msvideo")) return "avi";
    if (!strcasecmp(mime,"video/ogg")) return "ogv";
    if (!strncasecmp(mime,"video/",6)) {
        for (int i=0; exts[i]; i++) if (!strcasecmp(mime+6,exts[i])) return exts[i];
        return "video";
    }
    if (*mime && strcasecmp(mime,"application/octet-stream")) return NULL;
    const char *end = strchr(u->path,'?');
    if (!end) end = u->path + strlen(u->path);
    for (int i=0; exts[i]; i++) {
        size_t n = strlen(exts[i]);
        if ((size_t)(end-u->path)>n && end[-(int)n-1]=='.' && !strncasecmp(end-n,exts[i],n))
            return exts[i];
    }
    return NULL;
}

static int download(const url_t *u, const char *ext) {
    char file[96], base[60];
    const char *start = u->path;
    for (const char *p = start; *p && *p != '?'; ++p) if (*p=='/') start=p+1;
    size_t len = 0;
    for (; *start && *start != '?' && *start != '.' && len < sizeof base-1; ++start)
        if (isalnum((unsigned char)*start) || *start=='_' || (*start=='-' && len))
            base[len++] = *start;
    base[len] = 0;
    if (!len) strcpy(base,"video");
    int fd = -1;
    for (int i=0; i<100; ++i) {
        if (i) snprintf(file,sizeof file,"%s-%d.%s",base,i,ext);
        else snprintf(file,sizeof file,"%s.%s",base,ext);
        fd = open(file,O_WRONLY|O_CREAT|O_EXCL,0600);
        if (fd >= 0) break;
    }
    if (fd < 0) return -1;
    printf("Saving %s\n",file);
    int bad = body(fd);
    if (close(fd) || bad) { unlink(file); return -1; }
    printf("Downloaded %u bytes\n",total);
    return 0;
}

static int run(const char *url) {
    static url_t u;
    static char next[CAP];
    int secure = 0, extracted = 0;
    for (int hop=0; hop<8; ++hop) {
        if (parse(url,&u) || (secure && !u.tls)) break;
        secure = u.tls;
        int code = headers(&u);
        if (code == 200) {
            const char *ext = extension(&u);
            if (ext) return download(&u,ext);
            if (extracted || !domain(u.host,"youtube.com") || !u.tls ||
                strcasecmp(mime,"text/html")) break;
            page = malloc(PAGE_MAX+1);
            if (!page || body(-1)) return -1;
            page[total] = 0;
            if (extract(page,next)) {
                fprintf(stderr,"No public progressive URL (ciphered and adaptive formats unsupported).\n");
                return -1;
            }
            extracted = 1;
        } else if ((code==301 || code==302 || code==303 || code==307 || code==308) && *location) {
            if (*location=='/') {
                if (location[1]=='/' || strlen(location)+strlen(u.authority)+9 >= CAP) break;
                strcpy(next,secure ? "https://" : "http://");
                strcat(next,u.authority);
                strcat(next,location);
            } else strcpy(next,location);
        } else {
            fprintf(stderr,"HTTP status %d (-1 indicates transport, TLS or header error)\n",code);
            return -1;
        }
        disconnect();
        url = next;
    }
    return -1;
}

int main(int argc, char **argv) {
    if (argc != 2 || !strcmp(argv[1],"--help") || !strcmp(argv[1],"-h")) {
        puts("Usage: yt-dlp URL\nEwokOS subset: direct HTTP(S) video or public YouTube progressive stream.");
        return argc == 2 ? 0 : 1;
    }
    int rc = run(argv[1]);
    disconnect();
    free(page);
#ifdef __ewokos__
    if (ctx) wolfSSL_CTX_free(ctx);
#endif
    if (rc) fprintf(stderr,"yt-dlp: download failed or unsupported video URL\n");
    return rc ? 1 : 0;
}
