#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int mock_fstat(int fd, struct stat* st);
static off_t mock_lseek(int fd, off_t offset, int whence);
static ssize_t mock_read(int fd, void* buf, size_t size);

#define fstat mock_fstat
#define lseek mock_lseek
#define read mock_read
#define main wc_main
#include "../wc.c"
#undef main
#undef read
#undef lseek
#undef fstat

static struct {
    mode_t mode;
    off_t reported_size;
    off_t size;
    off_t offset;
    int seek_error;
    int read_error;
    unsigned reads;
    unsigned seeks;
} input;

static int mock_fstat(int fd, struct stat* st) {
    assert(fd == STDIN_FILENO);
    st->st_mode = input.mode;
    st->st_size = input.reported_size;
    return 0;
}

static off_t mock_lseek(int fd, off_t offset, int whence) {
    assert(fd == STDIN_FILENO);
    ++input.seeks;
    if(input.seek_error && whence == SEEK_SET) {
        errno = input.seek_error;
        return -1;
    }
    if(whence == SEEK_CUR) {
        assert(offset == 0);
        return input.offset;
    }
    assert(whence == SEEK_SET);
    input.offset = offset;
    return input.offset;
}

static ssize_t mock_read(int fd, void* buf, size_t size) {
    assert(fd == STDIN_FILENO);
    assert(size == IO_BUFSIZE);
    ++input.reads;
    if(input.read_error) {
        errno = input.read_error;
        return -1;
    }
    if(input.offset >= input.size)
        return 0;
    off_t remaining = input.size - input.offset;
    size_t n = remaining < (off_t)size ? (size_t)remaining : size;
    memset(buf, 'x', n);
    input.offset += (off_t)n;
    return (ssize_t)n;
}

static void reset(mode_t mode, off_t size, off_t offset) {
    memset(&input, 0, sizeof(input));
    input.mode = mode;
    input.reported_size = size;
    input.size = size;
    input.offset = offset;
}

static void check_prefix(unsigned long long expected, off_t offset,
        unsigned reads, unsigned seeks) {
    char buf[IO_BUFSIZE];
    unsigned long long bytes = 0;
    assert(count_file_prefix(STDIN_FILENO, buf, &bytes) == 0);
    assert(bytes == expected);
    assert(input.offset == offset);
    assert(input.reads == reads);
    assert(input.seeks == seeks);
}

int main(void) {
    const off_t size = 64 * IO_BUFSIZE;

    reset(S_IFREG, size, 0);
    check_prefix(size, size, 1, 2);
    reset(S_IFREG, size, 123);
    check_prefix(size - 123, size, 1, 2);
    reset(S_IFREG, size, size + 3);
    check_prefix(0, size + 3, 0, 1);

    reset(S_IFREG, IO_BUFSIZE, 0);
    check_prefix(0, 0, 0, 0);
    reset(S_IFIFO, size, 0);
    check_prefix(0, 0, 0, 0);
    reset(S_IFREG, size, 123);
    input.seek_error = ESPIPE;
    check_prefix(0, 123, 0, 2);

    reset(S_IFREG, size, 123);
    input.size = 4096;
    check_prefix(0, 123, 1, 3);
    reset(S_IFREG, size, 123);
    input.size = size - 7;
    check_prefix(size - 7 - 123, size - 7, 1, 2);
    reset(S_IFREG, size, 123);
    input.read_error = EIO;
    check_prefix(0, 123, 1, 3);

    puts("wc byte count unit tests: PASS");
    return 0;
}
