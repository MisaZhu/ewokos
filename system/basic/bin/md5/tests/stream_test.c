#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int mock_fstat(int fd, struct stat* st);
static off_t mock_lseek(int fd, off_t offset, int whence);
static ssize_t mock_read(int fd, void* buf, size_t size);
static void* mock_malloc(size_t size);

#define fstat mock_fstat
#define lseek mock_lseek
#define read mock_read
#define malloc mock_malloc
#include "../../../libc/libewoksys/ewoksys/src/md5.c"
#undef malloc
#undef read
#undef lseek
#undef fstat

static uint8_t input[2 * 1024 * 1024 + 13];
static struct {
    mode_t mode;
    off_t reported;
    size_t length, offset, chunk, largest_read, alloc_limit;
    int stat_error, seek_error, read_error;
    unsigned reads, allocations;
} file;

static void reset(size_t length) {
    memset(&file, 0, sizeof(file));
    file.mode = S_IFREG;
    file.reported = length;
    file.length = length;
    file.chunk = sizeof(input);
    file.alloc_limit = SIZE_MAX;
}

static int mock_fstat(int fd, struct stat* st) {
    assert(fd == 42);
    if(file.stat_error) {
        errno = file.stat_error;
        return -1;
    }
    st->st_mode = file.mode;
    st->st_size = file.reported;
    return 0;
}

static off_t mock_lseek(int fd, off_t offset, int whence) {
    assert(fd == 42 && S_ISREG(file.mode));
    assert(offset == 0 && whence == SEEK_CUR);
    if(file.seek_error) {
        errno = file.seek_error;
        return -1;
    }
    return (off_t)file.offset;
}

static void* mock_malloc(size_t size) {
    ++file.allocations;
    assert(size <= 1024 * 1024);
    if(size > file.alloc_limit) {
        errno = ENOMEM;
        return NULL;
    }
    return malloc(size);
}

static ssize_t mock_read(int fd, void* buf, size_t size) {
    assert(fd == 42 && size > 0 && size <= 1024 * 1024);
    if(size > file.largest_read)
        file.largest_read = size;
    ++file.reads;
    if(file.read_error && (file.reads == 2 || file.length == 0)) {
        errno = file.read_error;
        file.read_error = 0;
        return -1;
    }
    if(file.offset >= file.length)
        return 0;
    if(size > file.chunk)
        size = file.chunk;
    if(size > file.length - file.offset)
        size = file.length - file.offset;
    memcpy(buf, input + file.offset, size);
    file.offset += size;
    return (ssize_t)size;
}

static void check_success(void) {
    uint8_t expected[16], actual[16];
    size_t start = file.offset;
    size_t count = start < file.length ? file.length - start : 0;
    md5_encode(input + start, count, expected);
    assert(md5_encode_fd(42, actual) == 0);
    assert(file.offset == start + count && file.read_error == 0);
    assert(memcmp(actual, expected, sizeof(actual)) == 0);
}

static void check_failure(int error) {
    uint8_t digest[16], unchanged[16];
    memset(unchanged, 0xa5, sizeof(unchanged));
    memcpy(digest, unchanged, sizeof(digest));
    assert(md5_encode_fd(42, digest) == -1);
    assert(errno == error);
    assert(memcmp(digest, unchanged, sizeof(digest)) == 0);
}

static void check_lengths(void) {
    /* EwokOS storage drivers may report zero on failed block reads. */
    reset(0);
    file.reported = 4096;
    check_failure(EIO);
    reset(16385);
    file.reported = 65536;
    file.offset = 37;
    check_failure(EIO);

    reset(0);
    file.reported = -1073741824; /* 3 GiB narrowed to signed 32-bit off_t */
    check_failure(EOVERFLOW);
    assert(file.reads == 0);
    reset(0);
    file.stat_error = EOVERFLOW;
    check_failure(EOVERFLOW);
    /* A 4 GiB size can narrow to zero. The driver's error must still win. */
    reset(0);
    file.read_error = EOVERFLOW;
    check_failure(EOVERFLOW);
    reset(100);
    file.seek_error = EIO;
    check_failure(EIO);

    reset(16385);
    file.offset = 17;
    check_success();
    reset(100);
    file.offset = 101;
    check_success();
    reset(100);
    file.reported = 0; /* A zero size is not a substitute for reading to EOF. */
    check_success();
    reset(32785);
    file.mode = S_IFIFO;
    file.reported = 999999;
    check_success();
    assert(file.allocations == 0);
}

static void check_buffers(void) {
    reset(sizeof(input));
    check_success();
    /* Match the VFS transfer cap to avoid repeated FAT chain walks. */
    assert(file.largest_read == 1024 * 1024 && file.reads == 4);
    reset(sizeof(input));
    file.alloc_limit = 256 * 1024;
    check_success();
    assert(file.largest_read == 256 * 1024);
    reset(sizeof(input));
    file.alloc_limit = 0;
    check_success();
    assert(file.largest_read <= 16384);
    reset(sizeof(input));
    file.offset = file.length - 13;
    check_success();
    assert(file.allocations == 0);
    reset(262144);
    check_success();
    assert(file.largest_read == 262144);
}

int main(void) {
    /* Independent reference digests for the byte sequence 00 01 ... ff repeated. */
    static const struct {
        size_t size;
        const char* hex;
    } cases[] = {
        {0, "d41d8cd98f00b204e9800998ecf8427e"},
        {55, "6912ee65fff2d9f9ce2508cddf8bcda0"},
        {56, "51fdd1acda72405dfdfa03fcb85896d7"},
        {63, "48a6295221902e8e0938f773a7185e72"},
        {64, "b2d3f56bc197fd985d5965079b5e7148"},
        {65, "8bd7053801c768420faf816fadba971c"},
        {16383, "ef17d771a405e1effd7fb6a1f9950018"},
        {16384, "3df67097cee5e4cea36e0f941c134ffc"},
        {16385, "1edeafac309cfbf3520932643b3ab18f"},
        {32785, "3e73e78b76d15242495f3dab9de85d92"},
        {sizeof(input), "b49c3fa1e188734d912a9be758ece040"}
    };
    for(size_t i = 0; i < sizeof(input); ++i)
        input[i] = (uint8_t)i;
    for(size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        size_t size = cases[i].size;
        assert(strcmp(md5_encode_str(input, size), cases[i].hex) == 0);
        reset(size);
        check_success();
        reset(size);
        file.chunk = size > 32785 ? 4097 : 1;
        check_success();
        reset(size);
        file.chunk = 97;
        check_success();
    }
    reset(32785);
    file.chunk = 17;
    file.read_error = EINTR;
    check_success();
    reset(32785);
    file.chunk = 73;
    file.read_error = EAGAIN;
    check_success();
    reset(sizeof(input));
    file.read_error = EIO;
    check_failure(EIO);
    check_lengths();
    check_buffers();
    puts("md5 stream tests: PASS");
    return 0;
}
