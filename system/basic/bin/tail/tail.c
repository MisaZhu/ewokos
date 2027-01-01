/* tail - output the last part of file(s).
   Command-line and output-format compatible with GNU coreutils tail.

   Prints the last 10 lines (or the count selected by -n/-c) of each FILE to
   standard output.  With more than one FILE, precede each with a header giving
   the file name.  With no FILE, or when FILE is -, read standard input.

   Supported syntax mirrors src/tail.c:
     -c, --bytes=[+]NUM    last NUM bytes; leading '+' = start at byte NUM
     -n, --lines=[+]NUM    last NUM lines; leading '+' = start at line NUM
     -q, --quiet, --silent never print headers
     -v, --verbose         always print headers
     -z, --zero-terminated line delimiter is NUL, not newline
     -f, --follow[={name|descriptor}]  output appended data as the file grows
     -F                    same as --follow=name --retry
     -s, --sleep-interval=N  with -f, sleep N seconds between iterations
         --retry           keep trying to open a file if it is inaccessible
         --pid=PID         with -f, terminate after process PID dies
         --max-unchanged-stats=N  (accepted; identity is rechecked every pass)
     --help, --version
   NUM may carry a multiplier suffix (b 512, kB 1000, K 1024, MB, M, ... and
   the binary KiB/MiB/... forms).  The obsolete "-NUM[cbl]" first-argument
   form is accepted too.

   Strategy suited to EwokOS: the last N lines of a regular file are located
   by scanning backwards in blocks from EOF (no whole-file buffering); the
   last N bytes use fstat()/lseek().  Non-seekable input keeps a ring bounded
   by min(N, input).  -f polls with usleep(): regular files are re-fstat'ed
   for growth/truncation, --follow=name re-stats the path and reopens when
   (st_dev,st_ino) changes.  stdout is unbuffered here, so the raw write()
   below interleaves in order with the printf() headers. */

#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <stdint.h>
#include <getopt.h>
#include <sys/stat.h>
#include <sys/types.h>

#ifdef __ewokos__
#include <ewoksys/proc.h>
#else
#include <signal.h>
#endif

#define IO_BUFSIZE 8192
#define DEFAULT_NUMBER 10

/* "Essentially unlimited" count, matching GNU tail's UINTMAX_MAX sentinel:
   for tail it means "output everything", for +NUM it means "output nothing". */
#define N_INF ((uintmax_t)-1)

/* When to print the "==> FILE <==" filename banners. */
enum header_mode { HEADERS_MULTIPLE = 0, HEADERS_ALWAYS, HEADERS_NEVER };

/* -f / -F mode of operation. */
enum follow_mode { FOLLOW_NONE = 0, FOLLOW_DESCRIPTOR, FOLLOW_NAME };

/* Character that separates lines: '\n', or NUL under -z. */
static char line_end = '\n';

/* Non-zero once the banner policy has selected header printing. */
static int print_headers = 0;

/* Zero after the first banner, so a blank separator precedes every later one. */
static int header_first = 1;

/* Set once standard input has been read, so it can be closed at exit. */
static int have_read_stdin = 0;

static enum follow_mode follow_mode = FOLLOW_NONE;
static int retry = 0;
static useconds_t sleep_interval = 1000000;   /* -s, default 1 second */
static int monitor_pid = -1;                  /* --pid */

/* Index of the file that produced the last -f output, so a banner is printed
   only when the output switches to a different file (GNU behaviour). */
static int last_output_idx = -1;

static int is_digit(int c) {
    return c >= '0' && c <= '9';
}

static void memory_exhausted(void) {
    fprintf(stderr, "tail: memory exhausted\n");
    exit(1);
}

/* Write SIZE bytes from DATA to stdout, looping over short writes and parking
   on EAGAIN/EINTR.  A hard error (e.g. EPIPE when the reader went away) just
   stops the copy, as tail is never able to deliver the rest anyway. */
static void out(const void* data, size_t size) {
    const char* p = (const char*)data;
    while(size > 0) {
        ssize_t w = write(1, p, size);
        if(w > 0) {
            p += w;
            size -= (size_t)w;
            continue;
        }
        if(w < 0 && (errno == EAGAIN || errno == EINTR)) {
            errno = 0;
            continue;
        }
        break;
    }
}

/* Read up to SIZE bytes into BUF, retrying EAGAIN/EINTR.  Returns the byte
   count, 0 at EOF, or -1 on a real error (with errno set). */
static ssize_t read_retry(int fd, void* buf, size_t size) {
    while(1) {
        ssize_t r = read(fd, buf, size);
        if(r < 0 && (errno == EAGAIN || errno == EINTR)) {
            errno = 0;
            continue;
        }
        return r;
    }
}

static void error_read(const char* filename, int e) {
    fprintf(stderr, "tail: error reading '%s': %s\n", filename, strerror(e));
}

/* GNU write_header(): a blank line before every banner except the first.
   The flush keeps the banner ahead of the raw write() data even where stdout
   is buffered; on EwokOS stdout is unbuffered, so it is a harmless no-op. */
static void write_header(const char* filename) {
    printf("%s==> %s <==\n", header_first ? "" : "\n", filename);
    header_first = 0;
    fflush(stdout);
}

/* Interpret the multiplier suffix at S (b, K/kB/KiB, M, G, ... R, Q).
   Returns 0 and stores the factor in *MULT, -1 for an unknown suffix, or
   -2 when the factor itself overflows uintmax_t. */
static int parse_multiplier(const char* s, uintmax_t* mult) {
    int e;
    uintmax_t base, m;
    int i;

    if(s[0] == '\0') { *mult = 1; return 0; }
    if(s[0] == 'b' && s[1] == '\0') { *mult = 512; return 0; }

    switch(s[0]) {
    case 'k': case 'K': e = 1; break;
    case 'm': case 'M': e = 2; break;
    case 'G': e = 3; break;
    case 'T': e = 4; break;
    case 'P': e = 5; break;
    case 'E': e = 6; break;
    case 'Z': e = 7; break;
    case 'Y': e = 8; break;
    case 'R': e = 9; break;
    case 'Q': e = 10; break;
    default: return -1;
    }

    if(s[1] == '\0')                                       base = 1024; /* K  */
    else if(s[1] == 'B' && s[2] == '\0')                   base = 1000; /* kB */
    else if((s[1] == 'i' || s[1] == 'I') && s[2] == 'B'
            && s[3] == '\0')                               base = 1024; /* KiB */
    else return -1;

    m = 1;
    for(i = 0; i < e; i++) {
        if(m > N_INF / base) return -2;
        m *= base;
    }
    *mult = m;
    return 0;
}

/* Parse a run of decimal digits at S into *OUT, clamping to N_INF on
   overflow.  *END receives the first byte past the digits.  Returns non-zero
   if at least one digit was consumed. */
static int parse_digits(const char* s, uintmax_t* out, const char** end) {
    uintmax_t v = 0;
    int any = 0;
    while(is_digit((unsigned char)*s)) {
        uintmax_t d = (uintmax_t)(*s - '0');
        any = 1;
        if(v > (N_INF - d) / 10) {          /* saturate, keep eating digits */
            v = N_INF;
            while(is_digit((unsigned char)*s)) s++;
            break;
        }
        v = v * 10 + d;
        s++;
    }
    *end = s;
    *out = v;
    return any;
}

static void invalid_number(int count_lines, const char* s) {
    fprintf(stderr, "tail: %s: '%s'\n",
            count_lines ? "invalid number of lines" : "invalid number of bytes",
            s);
    exit(1);
}

/* GNU string_to_integer(): decimal digits with an optional multiplier suffix.
   Bad input is a fatal diagnostic; overflow silently saturates to N_INF
   (XTOINT_MAX_QUIET). */
static uintmax_t string_to_integer(int count_lines, const char* s) {
    const char* p = s;
    const char* after;
    uintmax_t val, mult;
    int mr;

    while(*p == ' ' || *p == '\t') p++;
    if(*p == '+') p++;

    if(!is_digit((unsigned char)*p))
        invalid_number(count_lines, s);

    parse_digits(p, &val, &after);

    mr = parse_multiplier(after, &mult);
    if(mr == -1)
        invalid_number(count_lines, s);
    if(mr == -2 || (val != 0 && mult > N_INF / val))
        val = N_INF;
    else
        val *= mult;
    return val;
}

/* Copy FD to stdout until EOF.  Returns 0, or -1 on a read error. */
static int copy_fd(int fd, const char* filename) {
    char buf[IO_BUFSIZE];
    while(1) {
        ssize_t r = read_retry(fd, buf, sizeof(buf));
        if(r < 0) { error_read(filename, errno); return -1; }
        if(r == 0) return 0;
        out(buf, (size_t)r);
    }
}

/* Output the last N bytes of a non-seekable FD (ring bounded by min(N, input)),
   or everything from byte N on when FROM_START. */
static int pipe_bytes(int fd, const char* filename, uintmax_t n, int from_start) {
    char buf[IO_BUFSIZE];

    if(from_start) {
        uintmax_t skip = (n == 0) ? 0 : n - 1;  /* +0 is treated as +1 */
        while(skip > 0) {
            size_t want = (skip > sizeof(buf)) ? sizeof(buf) : (size_t)skip;
            ssize_t r = read_retry(fd, buf, want);
            if(r < 0) { error_read(filename, errno); return -1; }
            if(r == 0) return 0;
            skip -= (uintmax_t)r;
        }
        return copy_fd(fd, filename);
    }

    if(n == 0) return 0;                        /* last 0 bytes: nothing */
    if(n == N_INF) return copy_fd(fd, filename);

    {
        char* ring = NULL;
        size_t cap = 0, count = 0, pos = 0;
        int rc = 0;
        while(1) {
            ssize_t r = read_retry(fd, buf, sizeof(buf));
            ssize_t i = 0;
            if(r < 0) { error_read(filename, errno); rc = -1; break; }
            if(r == 0) break;
            while(i < r) {
                size_t avail = (size_t)(r - i);
                if(count < n) {
                    size_t room, k;
                    if(count == cap) {
                        size_t ncap = cap ? cap * 2 : 256;
                        char* nb;
                        if((uintmax_t)ncap > n) ncap = (size_t)n;
                        nb = (char*)realloc(ring, ncap);
                        if(nb == NULL) memory_exhausted();
                        ring = nb;
                        cap = ncap;
                    }
                    room = cap - count;
                    k = room < avail ? room : avail;
                    memcpy(ring + count, buf + i, k);
                    count += k;
                    i += (ssize_t)k;
                } else {
                    size_t room = cap - pos;    /* cap == n here */
                    size_t k = room < avail ? room : avail;
                    memcpy(ring + pos, buf + i, k);
                    i += (ssize_t)k;
                    pos += k;
                    if(pos == cap) pos = 0;
                }
            }
        }
        if(rc == 0) {
            if(count < cap) {
                out(ring, count);
            } else {                            /* full: oldest starts at pos */
                out(ring + pos, cap - pos);
                out(ring, pos);
            }
        }
        free(ring);
        return rc;
    }
}

/* Output the last N bytes of FD, or everything from byte N on. */
static int tail_bytes(int fd, const char* filename, uintmax_t n, int from_start) {
    struct stat st;

    if(fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
        uintmax_t sz = (uintmax_t)st.st_size;
        uintmax_t start;
        if(from_start) {
            start = (n == 0) ? 0 : n - 1;
            if(start >= sz) return 0;
        } else {
            if(n == 0) return 0;
            start = (n >= sz) ? 0 : (sz - n);
        }
        if(lseek(fd, (off_t)start, SEEK_SET) != (off_t)start) {
            error_read(filename, errno);
            return -1;
        }
        return copy_fd(fd, filename);
    }
    return pipe_bytes(fd, filename, n, from_start);
}

/* A ring of whole lines, holding at most N of them. */
typedef struct { char* data; size_t len; } linebuf_t;
typedef struct {
    linebuf_t* ring;
    size_t cap;
    size_t count;
    size_t pos;
    uintmax_t n;
} linering_t;

/* Take ownership of DATA (LEN bytes) as the newest line, evicting the oldest
   once the ring is full.  Nothing is written until the final flush. */
static void linering_push(linering_t* L, char* data, size_t len) {
    if(L->count < L->n) {
        if(L->count == L->cap) {
            size_t ncap = L->cap ? L->cap * 2 : 16;
            linebuf_t* nr;
            if((uintmax_t)ncap > L->n) ncap = (size_t)L->n;
            nr = (linebuf_t*)realloc(L->ring, ncap * sizeof(linebuf_t));
            if(nr == NULL) memory_exhausted();
            L->ring = nr;
            L->cap = ncap;
        }
        L->ring[L->count].data = data;
        L->ring[L->count].len = len;
        L->count++;
    } else {
        free(L->ring[L->pos].data);
        L->ring[L->pos].data = data;
        L->ring[L->pos].len = len;
        L->pos = (L->pos + 1) % L->cap;         /* cap == n once full */
    }
}

/* Emit the buffered lines oldest-first. */
static void linering_flush(linering_t* L) {
    size_t i;
    if(L->count < L->cap) {
        for(i = 0; i < L->count; i++)
            out(L->ring[i].data, L->ring[i].len);
    } else {
        for(i = 0; i < L->cap; i++) {
            size_t idx = (L->pos + i) % L->cap;
            out(L->ring[idx].data, L->ring[idx].len);
        }
    }
}

static void linering_free(linering_t* L) {
    size_t i;
    for(i = 0; i < L->count; i++)
        free(L->ring[i].data);
    free(L->ring);
}

/* Output the last N lines of a non-seekable FD, or everything from line N on. */
static int pipe_lines(int fd, const char* filename, uintmax_t n, int from_start) {
    char buf[IO_BUFSIZE];

    if(from_start) {
        uintmax_t skip = (n == 0) ? 0 : n - 1;  /* +0 is treated as +1 */
        while(skip > 0) {
            ssize_t r = read_retry(fd, buf, sizeof(buf));
            ssize_t i;
            if(r < 0) { error_read(filename, errno); return -1; }
            if(r == 0) return 0;
            for(i = 0; i < r; i++) {
                if(buf[i] == line_end && --skip == 0) {
                    out(buf + i + 1, (size_t)(r - i - 1));
                    return copy_fd(fd, filename);
                }
            }
        }
        return copy_fd(fd, filename);
    }

    if(n == 0) return 0;                        /* last 0 lines: nothing */
    if(n == N_INF) return copy_fd(fd, filename);

    {
        linering_t L;
        char* cur = NULL;
        size_t cur_len = 0, cur_cap = 0;
        int rc = 0;

        L.ring = NULL; L.cap = 0; L.count = 0; L.pos = 0; L.n = n;

        while(1) {
            ssize_t r = read_retry(fd, buf, sizeof(buf));
            ssize_t i;
            if(r < 0) { error_read(filename, errno); rc = -1; break; }
            if(r == 0) break;
            for(i = 0; i < r; i++) {
                char c = buf[i];
                if(cur_len + 1 > cur_cap) {
                    size_t ncap = cur_cap ? cur_cap * 2 : 256;
                    char* nb = (char*)realloc(cur, ncap);
                    if(nb == NULL) memory_exhausted();
                    cur = nb;
                    cur_cap = ncap;
                }
                cur[cur_len++] = c;
                if(c == line_end) {
                    linering_push(&L, cur, cur_len);
                    cur = NULL; cur_len = 0; cur_cap = 0; /* ownership moved */
                }
            }
        }

        /* A trailing partial line (no final delimiter) still counts as a line. */
        if(cur_len > 0) {
            if(rc == 0)
                linering_push(&L, cur, cur_len);
            else
                free(cur);
            cur = NULL;
        }

        if(rc == 0)
            linering_flush(&L);
        linering_free(&L);
        free(cur);
        return rc;
    }
}

/* Position FD just after the (N-1)th delimiter, so the rest is "+N lines".
   Returns 0 positioned, 1 when EOF came first (nothing to print), -1 error. */
static int skip_lines(int fd, const char* filename, uintmax_t n) {
    char buf[IO_BUFSIZE];
    uintmax_t skip = (n == 0) ? 0 : n - 1;

    while(skip > 0) {
        ssize_t r = read_retry(fd, buf, sizeof(buf));
        ssize_t i;
        if(r < 0) { error_read(filename, errno); return -1; }
        if(r == 0) return 1;
        for(i = 0; i < r; i++) {
            if(buf[i] == line_end && --skip == 0) {
                off_t pos = lseek(fd, 0, SEEK_CUR);
                if(pos < 0) { error_read(filename, errno); return -1; }
                pos -= (off_t)(r - i - 1);
                if(lseek(fd, pos, SEEK_SET) != pos) {
                    error_read(filename, errno);
                    return -1;
                }
                return 0;
            }
        }
    }
    return 0;
}

/* Output the last N lines of a regular file by scanning backwards from EOF in
   IO_BUFSIZE blocks, then copying from the located start.  When FROM_START,
   scan forward to line N instead. */
static int file_lines(int fd, const char* filename, uintmax_t n, int from_start) {
    struct stat st;
    uintmax_t sz;
    char buf[IO_BUFSIZE];
    uintmax_t needed;
    uintmax_t seen = 0;
    uintmax_t block_end;
    uintmax_t start = 0;
    ssize_t r;
    char last;

    if(fstat(fd, &st) != 0) { error_read(filename, errno); return -1; }
    sz = (uintmax_t)st.st_size;

    if(from_start) {
        int rc = skip_lines(fd, filename, n);
        if(rc != 0) return (rc < 0) ? -1 : 0;
        return copy_fd(fd, filename);
    }

    if(n == 0 || sz == 0) return 0;             /* last 0 lines / empty file */
    if(n == N_INF) {
        if(lseek(fd, 0, SEEK_SET) != 0) { error_read(filename, errno); return -1; }
        return copy_fd(fd, filename);
    }

    /* A file ending in the delimiter needs N+1 delimiters to bracket the last
       N lines; a trailing partial line counts as a line, so then only N. */
    if(lseek(fd, (off_t)(sz - 1), SEEK_SET) != (off_t)(sz - 1)) {
        error_read(filename, errno);
        return -1;
    }
    r = read_retry(fd, &last, 1);
    if(r < 0) { error_read(filename, errno); return -1; }
    if(r == 0) return 0;
    needed = n + ((last == line_end) ? 1 : 0);
    if(needed < n) needed = N_INF;              /* overflow: whole file */

    block_end = sz;
    while(block_end > 0) {
        size_t want = (block_end > sizeof(buf)) ? sizeof(buf) : (size_t)block_end;
        uintmax_t block_start = block_end - want;
        ssize_t i;
        if(lseek(fd, (off_t)block_start, SEEK_SET) != (off_t)block_start) {
            error_read(filename, errno);
            return -1;
        }
        r = read_retry(fd, buf, want);
        if(r < 0) { error_read(filename, errno); return -1; }
        if(r == 0) break;
        for(i = r - 1; i >= 0; i--) {
            if(buf[i] == line_end && ++seen == needed) {
                start = block_start + (uintmax_t)i + 1;
                goto found;
            }
        }
        block_end = block_start;
    }
found:
    if(lseek(fd, (off_t)start, SEEK_SET) != (off_t)start) {
        error_read(filename, errno);
        return -1;
    }
    return copy_fd(fd, filename);
}

/* Output the last N lines of FD (any type), or everything from line N on. */
static int tail_lines(int fd, const char* filename, uintmax_t n, int from_start) {
    struct stat st;
    if(fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
        return file_lines(fd, filename, n, from_start);
    return pipe_lines(fd, filename, n, from_start);
}

/* Dispatch one already-open FD according to the parsed mode. */
static int tail(int fd, const char* filename, uintmax_t n_units,
        int count_lines, int from_start) {
    if(print_headers)
        write_header(filename);

    if(count_lines)
        return tail_lines(fd, filename, n_units, from_start);
    return tail_bytes(fd, filename, n_units, from_start);
}

/* ---- -f follow -------------------------------------------------------- */

/* One operand under watch.  POS tracks how much of a regular file has been
   emitted; ST holds its last known identity for --follow=name. */
typedef struct {
    const char* name;       /* display name ("standard input" for "-") */
    const char* path;       /* real path, NULL for stdin */
    int fd;
    off_t pos;
    struct stat st;
    int warned_missing;     /* --retry: already reported inaccessible */
} file_t;

static int pid_alive(int pid) {
#ifdef __ewokos__
    /* kill(pid, 0) would send a real SIG_STOP on EwokOS, so ask the kernel
       for the process table entry instead (0 = UNUSED, 7 = ZOMBIE). */
    procinfo_t info;
    if(proc_info(pid, &info) != 0)
        return 0;
    return info.state != 0 && info.state != 7;
#else
    return kill(pid, 0) == 0;
#endif
}

/* Banner before -f output when it switches to a different file. */
static void follow_header(file_t* f, int idx) {
    if(print_headers && idx != last_output_idx)
        write_header(f->name);
    last_output_idx = idx;
}

/* Regular file grew (or was truncated): emit whatever is new. */
static void check_file_growth(file_t* f, int idx) {
    struct stat st;
    if(fstat(f->fd, &st) != 0)
        return;
    if(!S_ISREG(st.st_mode))
        return;
    if((uintmax_t)st.st_size < (uintmax_t)f->pos) {
        fprintf(stderr, "tail: '%s': file truncated\n", f->name);
        f->pos = 0;
    }
    if((uintmax_t)st.st_size > (uintmax_t)f->pos) {
        char buf[IO_BUFSIZE];
        if(lseek(f->fd, f->pos, SEEK_SET) != f->pos)
            return;
        follow_header(f, idx);
        while(1) {
            ssize_t r = read_retry(f->fd, buf, sizeof(buf));
            if(r <= 0) break;
            out(buf, (size_t)r);
            f->pos += (off_t)r;
        }
    }
    f->st = st;
}

/* Non-regular descriptor under -f: drain whatever is available right now.
   A single read() (no EAGAIN retry) keeps the poll loop moving. */
static void check_pipe_growth(file_t* f, int idx) {
    char buf[IO_BUFSIZE];
    while(1) {
        ssize_t r = read(f->fd, buf, sizeof(buf));
        if(r > 0) {
            follow_header(f, idx);
            out(buf, (size_t)r);
            continue;
        }
        if(r < 0 && (errno == EAGAIN || errno == EINTR)) {
            errno = 0;
            return;
        }
        return;                                 /* EOF or hard error */
    }
}

/* --follow=name: re-stat the path, reopening when the file is replaced or
   (with --retry) appears/disappears. */
static void check_name(file_t* f, int idx) {
    struct stat st;
    int have = (stat(f->path, &st) == 0);

    if(have) {
        if(f->fd < 0) {
            f->fd = open(f->path, O_RDONLY);
            if(f->fd < 0) return;
            fprintf(stderr, "tail: '%s' has appeared; following new file\n",
                    f->name);
            f->pos = 0;
            f->st = st;
            f->warned_missing = 0;
            follow_header(f, idx);
            copy_fd(f->fd, f->name);            /* new file: dump it whole */
            f->pos = lseek(f->fd, 0, SEEK_CUR);
            return;
        }
        if(st.st_ino != f->st.st_ino || st.st_dev != f->st.st_dev) {
            int nfd = open(f->path, O_RDONLY);
            if(nfd < 0) return;
            fprintf(stderr, "tail: '%s' has been replaced; following new file\n",
                    f->name);
            close(f->fd);
            f->fd = nfd;
            f->pos = 0;
            f->st = st;
            follow_header(f, idx);
            copy_fd(f->fd, f->name);            /* new file: dump it whole */
            f->pos = lseek(f->fd, 0, SEEK_CUR);
            return;
        }
        f->warned_missing = 0;
    } else if(retry && f->fd >= 0) {
        if(!f->warned_missing) {
            fprintf(stderr,
                    "tail: '%s' has become inaccessible: %s\n",
                    f->name, strerror(errno));
            f->warned_missing = 1;
        }
        close(f->fd);
        f->fd = -1;
    }
}

/* The -f poll loop: watch every operand until --pid's process dies (or
   forever).  Regular files are checked for growth, pipes are drained. */
static void follow_files(file_t* files, int nfiles) {
    while(1) {
        int i;
        for(i = 0; i < nfiles; i++) {
            file_t* f = &files[i];
            if(follow_mode == FOLLOW_NAME && f->path != NULL)
                check_name(f, i);
            if(f->fd < 0)
                continue;
            if(f->path == NULL || !S_ISREG(f->st.st_mode))
                check_pipe_growth(f, i);
            else
                check_file_growth(f, i);
        }
        if(monitor_pid >= 0 && !pid_alive(monitor_pid))
            break;
        usleep(sleep_interval);
    }
}

/* ---- operands --------------------------------------------------------- */

/* Open FILENAME ("-" for standard input), tail it, and record it in *F for
   the follow loop.  With --retry a missing file is reported once and left
   pending instead of failing. */
static int tail_file(const char* filename, uintmax_t n_units,
        int count_lines, int from_start, file_t* f) {
    int fd;
    int ok;
    int is_stdin = (strcmp(filename, "-") == 0);

    memset(f, 0, sizeof(*f));
    f->fd = -1;

    if(is_stdin) {
        have_read_stdin = 1;
        fd = 0;
        f->name = "standard input";
        f->path = NULL;
    } else {
        f->name = filename;
        f->path = filename;
        fd = open(filename, O_RDONLY);
        if(fd < 0) {
            if(retry && follow_mode == FOLLOW_NAME) {
                fprintf(stderr, "tail: cannot open '%s' for reading: %s\n",
                        filename, strerror(errno));
                f->warned_missing = 1;
                return 0;                       /* keep polling for it */
            }
            fprintf(stderr, "tail: cannot open '%s' for reading: %s\n",
                    filename, strerror(errno));
            return -1;
        }
    }
    f->fd = fd;

    ok = tail(fd, f->name, n_units, count_lines, from_start);

    if(fstat(fd, &f->st) != 0)
        memset(&f->st, 0, sizeof(f->st));
    f->pos = lseek(fd, 0, SEEK_CUR);
    if(f->pos < 0)
        f->pos = 0;

    if(!is_stdin && follow_mode == FOLLOW_NONE)
        close(fd);
    if(follow_mode == FOLLOW_NONE)
        f->fd = -1;
    return ok;
}

static void usage(int status) {
    if(status != 0) {
        fputs("Try 'tail --help' for more information.\n", stderr);
        exit(status);
    }
    fputs(
"Usage: tail [OPTION]... [FILE]...\n"
"Print the last 10 lines of each FILE to standard output.\n"
"With more than one FILE, precede each with a header giving the file name.\n"
"\n"
"With no FILE, or when FILE is -, read standard input.\n"
"\n"
"Mandatory arguments to long options are mandatory for short options too.\n"
"  -c, --bytes=[+]NUM         output the last NUM bytes; or use -c +NUM to\n"
"                               output starting with byte NUM of each file\n"
"  -f, --follow[={name|descriptor}]\n"
"                             output appended data as the file grows;\n"
"                               an absent option argument means 'descriptor'\n"
"  -F                         same as --follow=name --retry\n"
"  -n, --lines=[+]NUM         output the last NUM lines, instead of the last 10;\n"
"                               or use -n +NUM to skip NUM-1 lines at the start\n"
"  -q, --quiet, --silent      never output headers giving file names\n"
"      --retry                keep trying to open a file if it is inaccessible\n"
"  -s, --sleep-interval=N     with -f, sleep for approximately N seconds\n"
"                               (default 1.0) between iterations\n"
"  -v, --verbose              always output headers giving file names\n"
"  -z, --zero-terminated      line delimiter is NUL, not newline\n"
"      --help                 display this help and exit\n"
"      --version              output version information and exit\n"
"\n"
"NUM may have a multiplier suffix:\n"
"b 512, kB 1000, K 1024, MB 1000*1000, M 1024*1024,\n"
"GB 1000*1000*1000, G 1024*1024*1024, and so on for T, P, E, Z, Y.\n"
"Binary prefixes can be used, too: KiB=K, MiB=M, and so on.\n"
"\n"
"With --follow (-f), tail defaults to following the file descriptor, which\n"
"means that even if a tail'ed file is renamed, tail will continue to track\n"
"its end.  Use --follow=name to track the actual name of the file instead,\n"
"so that rename, remove and recreate are followed too (with --retry).\n", stdout);
    exit(0);
}

/* --follow argument: unambiguous prefixes of "descriptor"/"name" (xargmatch). */
static enum follow_mode parse_follow_arg(const char* s) {
    size_t len = strlen(s);
    int d = (strncmp("descriptor", s, len) == 0);
    int n = (strncmp("name", s, len) == 0);
    if(len > 0 && d && !n) return FOLLOW_DESCRIPTOR;
    if(len > 0 && n && !d) return FOLLOW_NAME;
    fprintf(stderr, "tail: invalid argument '%s' for '--follow'\n", s);
    fputs("Valid arguments are:\n  - 'descriptor'\n  - 'name'\n", stderr);
    fputs("Try 'tail --help' for more information.\n", stderr);
    exit(1);
}

/* -s argument: non-negative (possibly fractional) seconds. */
static useconds_t parse_sleep_interval(const char* s) {
    char* end;
    double v;
    errno = 0;
    v = strtod(s, &end);
    if(end == s || *end != '\0' || errno != 0 || v < 0) {
        fprintf(stderr, "tail: invalid number of seconds: '%s'\n", s);
        exit(1);
    }
    if(v >= 4000.0)                             /* keep useconds_t in range */
        return 4000u * 1000000u;
    return (useconds_t)(v * 1000000.0);
}

int main(int argc, char** argv) {
    static const struct option long_options[] = {
        {"bytes",               required_argument, NULL, 'c'},
        {"lines",               required_argument, NULL, 'n'},
        {"quiet",               no_argument,       NULL, 'q'},
        {"silent",              no_argument,       NULL, 'q'},
        {"verbose",             no_argument,       NULL, 'v'},
        {"follow",              optional_argument, NULL, 'f'},
        {"retry",               no_argument,       NULL, 'R'},
        {"sleep-interval",      required_argument, NULL, 's'},
        {"max-unchanged-stats", required_argument, NULL, 'M'},
        {"pid",                 required_argument, NULL, 'P'},
        {"zero-terminated",     no_argument,       NULL, 'z'},
        {"help",                no_argument,       NULL, 'H'},
        {"version",             no_argument,       NULL, 'V'},
        {NULL, 0, NULL, 0}
    };

    enum header_mode header_mode = HEADERS_MULTIPLE;
    uintmax_t n_units = DEFAULT_NUMBER;
    int count_lines = 1;
    int from_start = 0;
    int ok = 1;
    int c;
    file_t* files;
    int nfiles;
    int i;

    /* Obsolete "-NUM[cbl]" syntax, honoured only as the first argument
       (modern GNU dropped the "+NUM" form).  Parse it, then hide it from
       getopt by shifting argv. */
    if(argc > 1 && argv[1][0] == '-'
            && is_digit((unsigned char)argv[1][1])) {
        char* a = argv[1];
        char* n_string;
        char* end_n_string;
        char multiplier_char = 0;

        n_string = ++a;

        do ++a; while(is_digit((unsigned char)*a));
        end_n_string = a;

        for(; *a; a++) {
            switch(*a) {
            case 'c': count_lines = 0; multiplier_char = 0; break;
            case 'b': case 'k': case 'm':
                count_lines = 0; multiplier_char = *a; break;
            case 'l': count_lines = 1; break;
            case 'f':
                follow_mode = FOLLOW_DESCRIPTOR; break;
            case 'q': header_mode = HEADERS_NEVER; break;
            case 'v': header_mode = HEADERS_ALWAYS; break;
            case 'z': line_end = '\0'; break;
            default:
                fprintf(stderr, "tail: invalid trailing option -- %c\n", *a);
                usage(1);
            }
        }

        *end_n_string = multiplier_char;
        if(multiplier_char)
            *(++end_n_string) = '\0';

        n_units = string_to_integer(count_lines, n_string);

        argv[1] = argv[0];
        argv++;
        argc--;
    }

    while((c = getopt_long(argc, argv, "c:n:fFqs:vz0123456789",
                    long_options, NULL)) != -1) {
        switch(c) {
        case 'c':
            count_lines = 0;
            from_start = (optarg[0] == '+');
            if(from_start) ++optarg;
            n_units = string_to_integer(count_lines, optarg);
            break;
        case 'n':
            count_lines = 1;
            from_start = (optarg[0] == '+');
            if(from_start) ++optarg;
            n_units = string_to_integer(count_lines, optarg);
            break;
        case 'f':
            if(optarg != NULL)
                follow_mode = parse_follow_arg(optarg);
            else if(follow_mode == FOLLOW_NONE)
                follow_mode = FOLLOW_DESCRIPTOR;
            break;
        case 'F':
            follow_mode = FOLLOW_NAME;
            retry = 1;
            break;
        case 'R': retry = 1; break;
        case 's': sleep_interval = parse_sleep_interval(optarg); break;
        case 'M':
            /* Identity is rechecked on every poll pass, so any threshold
               is honoured; validate the argument like GNU does. */
            (void)string_to_integer(1, optarg);
            break;
        case 'P': {
            uintmax_t p = string_to_integer(1, optarg);
            if(p == 0 || p > (uintmax_t)0x7fffffff) {
                fprintf(stderr, "tail: invalid PID: '%s'\n", optarg);
                exit(1);
            }
            monitor_pid = (int)p;
            break;
        }
        case 'q': header_mode = HEADERS_NEVER; break;
        case 'v': header_mode = HEADERS_ALWAYS; break;
        case 'z': line_end = '\0'; break;
        case 'H': usage(0); break;
        case 'V':
            fputs("tail (EwokOS) 1.0\n", stdout);
            return 0;
        default:
            if(is_digit(c))
                fprintf(stderr, "tail: invalid trailing option -- %c\n", c);
            usage(1);
        }
    }

    if(retry && follow_mode != FOLLOW_NAME) {
        fputs("tail: warning: --retry ignored; "
              "--retry is useful mainly when following by name\n", stderr);
        retry = 0;
    }

    if(header_mode == HEADERS_ALWAYS
            || (header_mode == HEADERS_MULTIPLE && optind < argc - 1))
        print_headers = 1;

    nfiles = (optind < argc) ? (argc - optind) : 1;
    files = (file_t*)calloc((size_t)nfiles, sizeof(file_t));
    if(files == NULL) memory_exhausted();

    if(optind < argc) {
        for(i = optind; i < argc; i++)
            if(tail_file(argv[i], n_units, count_lines, from_start,
                        &files[i - optind]) != 0)
                ok = 0;
    } else {
        if(tail_file("-", n_units, count_lines, from_start, &files[0]) != 0)
            ok = 0;
    }

    if(follow_mode != FOLLOW_NONE) {
        last_output_idx = -1;
        follow_files(files, nfiles);
    }

    for(i = 0; i < nfiles; i++)
        if(files[i].fd > 2)
            close(files[i].fd);
    free(files);

    if(have_read_stdin)
        close(0);

    return ok ? 0 : 1;
}