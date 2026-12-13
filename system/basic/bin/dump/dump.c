#include <stdio.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>

static int write_all_retry(int fd, const void* buf, size_t len) {
    const char* p = (const char*)buf;
    size_t off = 0;

    while(off < len) {
        ssize_t wr = write(fd, p + off, len - off);
        if(wr > 0) {
            off += (size_t)wr;
            continue;
        }
        if(wr < 0 && (errno == EAGAIN || errno == EINTR)) {
            usleep(1000);
            continue;
        }
        if(wr == 0 && errno == 0)
            errno = EPIPE;
        return -1;
    }
    return 0;
}

#define ROW_BYTES 16
#define BUF_SIZE 4096
/* Up to 20 decimal digits, two separators, hex, printable text and newline. */
#define MAX_ROW_SIZE (20 + 2 + 3 * ROW_BYTES + 2 + ROW_BYTES + 1)

static size_t format_row(char* out, unsigned long long line,
                         const unsigned char* data, size_t len) {
    static const char hex[] = "0123456789ABCDEF";
    char* p = out + snprintf(out, MAX_ROW_SIZE, "%6llu| ", line);
    for(size_t i = 0; i < len; ++i) {
        unsigned char c = data[i];
        *p++ = hex[c >> 4];
        *p++ = hex[c & 15];
        *p++ = ' ';
    }
    size_t pad = 3 * (ROW_BYTES - len);
    memset(p, ' ', pad);
    p += pad;
    *p++ = '|';
    *p++ = ' ';
    for(size_t i = 0; i < len; ++i) {
        unsigned char c = data[i];
        *p++ = (c > ' ' && c <= '~') ? (char)c : '.';
    }
    *p++ = '\n';
    return (size_t)(p - out);
}

int main(void) {
    static const char header[] =
        "      | 0  1  2  3  4  5  6  7  8  9  10 11 12 13 14 15 |\n"
        "      | ----------------------------------------------- |\n";
    static unsigned char input[BUF_SIZE];
    static char output[BUF_SIZE / ROW_BYTES * MAX_ROW_SIZE];
    unsigned long long line = 0;
    size_t pending = 0;

    if(write_all_retry(1, header, sizeof(header) - 1) < 0)
        return 1;

    for(;;) {
        ssize_t n = read(0, input + pending, sizeof(input) - pending);
        if(n < 0 && (errno == EAGAIN || errno == EINTR))
            continue;
        if(n <= 0) {
            /* A partial row supplies the final newline itself. */
            size_t len = 1;
            output[0] = '\n';
            if(pending)
                len = format_row(output, line, input, pending);
            return write_all_retry(1, output, len) < 0 || n < 0;
        }

        size_t total = pending + (size_t)n;
        size_t full = total - total % ROW_BYTES;
        size_t used = 0;
        for(size_t i = 0; i < full; i += ROW_BYTES)
            used += format_row(output + used, line++, input + i, ROW_BYTES);

        /* Flush complete rows before waiting for more input from a pipe. */
        if(write_all_retry(1, output, used) < 0)
            return 1;
        pending = total - full;
        if(pending)
            memmove(input, input + full, pending);
    }
}
