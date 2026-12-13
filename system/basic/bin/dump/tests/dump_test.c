#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static ssize_t mock_read(int fd, void* buf, size_t size);
static ssize_t mock_write(int fd, const void* buf, size_t size);

#define read mock_read
#define write mock_write
#define main dump_main
#include "../dump.c"
#undef main
#undef write
#undef read

static unsigned char data[8193];
static char captured[42000];
static size_t length, pos, written, chunk;
static int reads, writes, read_error, write_error;

static ssize_t mock_read(int fd, void* buf, size_t size) {
    assert(fd == 0 && size > 0);
    ++reads;
    if(chunk && reads == 2) {
        errno = EINTR;
        return -1;
    }
    if(pos == length && read_error) {
        errno = EIO;
        return -1;
    }
    if(chunk && size > chunk)
        size = chunk;
    if(size > length - pos)
        size = length - pos;
    memcpy(buf, data + pos, size);
    pos += size;
    return (ssize_t)size;
}

static ssize_t mock_write(int fd, const void* buf, size_t size) {
    assert(fd == 1 && size > 0);
    ++writes;
    if(write_error || (chunk && writes == 2)) {
        errno = write_error ? EPIPE : EAGAIN;
        return -1;
    }
    if(chunk && size > 13)
        size = 13;
    assert(written + size <= sizeof(captured));
    memcpy(captured + written, buf, size);
    written += size;
    return (ssize_t)size;
}

static void check(size_t count, size_t max_read) {
    length = count;
    chunk = max_read;
    pos = written = reads = writes = 0;
    assert(dump_main() == (read_error || write_error));
    if(write_error) {
        assert(!written && !reads);
        return;
    }

    static const char header[] =
        "      | 0  1  2  3  4  5  6  7  8  9  10 11 12 13 14 15 |\n"
        "      | ----------------------------------------------- |\n";
    size_t offset = sizeof(header) - 1;
    assert(pos == count && written >= offset);
    assert(memcmp(captured, header, offset) == 0);
    for(size_t i = 0; i < count; i += 16) {
        char row[100];
        int n = snprintf(row, sizeof(row), "%6u| ", (unsigned)(i / 16));
        for(size_t j = i; j < i + 16; ++j)
            n += j < count ? snprintf(row + n, sizeof(row) - n, "%02X ", (unsigned)data[j])
                           : snprintf(row + n, sizeof(row) - n, "   ");
        n += snprintf(row + n, sizeof(row) - n, "| ");
        for(size_t j = i; j < i + 16 && j < count; ++j)
            row[n++] = data[j] >= 33 && data[j] <= 126 ? (char)data[j] : '.';
        row[n++] = '\n';
        assert(offset + n <= written && memcmp(captured + offset, row, n) == 0);
        offset += n;
    }
    if(count % 16 == 0) {
        assert(offset < written && captured[offset] == '\n');
        ++offset;
    }
    assert(written == offset);
}

int main(void) {
    for(size_t i = 0; i < sizeof(data); ++i)
        data[i] = (unsigned char)i;
    for(size_t i = 0; i <= 32; ++i)
        check(i, 0);
    check(4095, 0);
    check(4096, 0);
    assert(reads == 2 && writes == 3); /* data + EOF, header + batch + newline */
    check(4097, 0);
    check(sizeof(data), 7);
    check(257, 1);

    char row[MAX_ROW_SIZE];
    assert(format_row(row, 1000000, data, 16) == 76);
    assert(memcmp(row, "1000000| 00 ", 12) == 0);
    assert(format_row(row, ULLONG_MAX, data, 16) == sizeof(row));

    read_error = 1;
    check(19, 0);
    read_error = 0;
    write_error = 1;
    check(256, 0);
    puts("dump formatting and I/O tests: PASS");
    return 0;
}
