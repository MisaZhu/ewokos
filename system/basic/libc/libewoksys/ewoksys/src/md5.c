#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <ewoksys/md5.h>

#define MD5_BLOCK_SIZE 64
#define BULK_READ_SIZE (1024 * 1024)
#define FALLBACK_READ_SIZE (256 * 1024)

typedef struct {
    uint32_t state[4];
    uint64_t length;
    uint8_t buffer[MD5_BLOCK_SIZE];
    size_t buffer_length;
} md5_context_t;

static const uint32_t md5_constants[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee,
    0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be,
    0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
    0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed,
    0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c,
    0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05,
    0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039,
    0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
    0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391
};

static const uint8_t md5_shifts[64] = {
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21
};

static uint32_t rotate_left(uint32_t value, uint32_t count) {
    return (value << count) | (value >> (32 - count));
}

static uint32_t load_le32(const uint8_t* p) {
    return (uint32_t)p[0] |
        ((uint32_t)p[1] << 8) |
        ((uint32_t)p[2] << 16) |
        ((uint32_t)p[3] << 24);
}

static void store_le32(uint8_t* p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static void md5_transform(md5_context_t* context, const uint8_t block[MD5_BLOCK_SIZE]) {
    uint32_t words[16];
    uint32_t a = context->state[0];
    uint32_t b = context->state[1];
    uint32_t c = context->state[2];
    uint32_t d = context->state[3];

    for(int i = 0; i < 16; i++)
        words[i] = load_le32(block + i * 4);

    for(uint32_t i = 0; i < 64; i++) {
        uint32_t f;
        uint32_t g;
        uint32_t saved_d;

        if(i < 16) {
            f = (b & c) | ((~b) & d);
            g = i;
        }
        else if(i < 32) {
            f = (d & b) | ((~d) & c);
            g = (5 * i + 1) % 16;
        }
        else if(i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) % 16;
        }
        else {
            f = c ^ (b | (~d));
            g = (7 * i) % 16;
        }

        saved_d = d;
        d = c;
        c = b;
        b += rotate_left(a + f + md5_constants[i] + words[g], md5_shifts[i]);
        a = saved_d;
    }

    context->state[0] += a;
    context->state[1] += b;
    context->state[2] += c;
    context->state[3] += d;
}

static void md5_init(md5_context_t* context) {
    context->state[0] = 0x67452301;
    context->state[1] = 0xefcdab89;
    context->state[2] = 0x98badcfe;
    context->state[3] = 0x10325476;
    context->length = 0;
    context->buffer_length = 0;
}

static void md5_update(md5_context_t* context, const uint8_t* data, size_t length) {
    context->length += length;

    if(context->buffer_length != 0) {
        size_t needed = MD5_BLOCK_SIZE - context->buffer_length;
        if(needed > length)
            needed = length;
        memcpy(context->buffer + context->buffer_length, data, needed);
        context->buffer_length += needed;
        data += needed;
        length -= needed;
        if(context->buffer_length == MD5_BLOCK_SIZE) {
            md5_transform(context, context->buffer);
            context->buffer_length = 0;
        }
    }

    while(length >= MD5_BLOCK_SIZE) {
        md5_transform(context, data);
        data += MD5_BLOCK_SIZE;
        length -= MD5_BLOCK_SIZE;
    }

    if(length != 0) {
        memcpy(context->buffer + context->buffer_length, data, length);
        context->buffer_length += length;
    }
}

static void md5_final(md5_context_t* context, uint8_t digest[MD5_DIGEST_SIZE]) {
    uint8_t padding[MD5_BLOCK_SIZE * 2] = { 0x80 };
    uint8_t length_bytes[8];
    uint64_t bit_length = context->length * 8;
    size_t padding_length = context->buffer_length < 56 ?
        56 - context->buffer_length : 120 - context->buffer_length;

    for(int i = 0; i < 8; i++)
        length_bytes[i] = (uint8_t)(bit_length >> (i * 8));

    md5_update(context, padding, padding_length);
    md5_update(context, length_bytes, sizeof(length_bytes));

    for(int i = 0; i < 4; i++)
        store_le32(digest + i * 4, context->state[i]);
}

static int md5_read(int fd, md5_context_t* context, uint8_t* buffer, size_t size) {
    while(1) {
        errno = 0;
        ssize_t count = read(fd, buffer, size);
        if(count > 0) {
            md5_update(context, buffer, count);
            continue;
        }
        if(count == 0)
            return 0;
        if(errno == EINTR)
            continue;
        if(errno == EAGAIN) {
            usleep(1000);
            continue;
        }
        return errno ? errno : EIO;
    }
}

int md5_encode_fd(int fd, uint8_t digest[MD5_DIGEST_SIZE]) {
    struct stat st;
    if(fstat(fd, &st) != 0)
        return -1;

    uint64_t expected = 0;
    if(S_ISREG(st.st_mode)) {
        if(st.st_size < 0) {
            errno = EOVERFLOW;
            return -1;
        }
        off_t start = lseek(fd, 0, SEEK_CUR);
        if(start < 0)
            return -1;
        if(start < st.st_size)
            expected = st.st_size - start;
    }

    /* Cap each read at 1 MiB and fall back to smaller buffers under pressure. */
    uint8_t small[16384];
    uint8_t* bulk = NULL;
    size_t size = expected < BULK_READ_SIZE ? (size_t)expected : BULK_READ_SIZE;
    if(size > sizeof(small)) {
        bulk = malloc(size);
        if(!bulk && size > FALLBACK_READ_SIZE) {
            size = FALLBACK_READ_SIZE;
            bulk = malloc(size);
        }
    }

    md5_context_t context;
    md5_init(&context);
    int error = bulk ? md5_read(fd, &context, bulk, size)
                     : md5_read(fd, &context, small, sizeof(small));
    free(bulk);
    /* A failed block read can look like EOF on ext3 and FAT32. */
    if(error || context.length < expected) {
        errno = error ? error : EIO;
        return -1;
    }
    md5_final(&context, digest);
    return 0;
}

void md5_encode(const uint8_t *initial_msg, uint32_t initial_len, uint8_t *digest) {
    md5_context_t context;
    md5_init(&context);
    md5_update(&context, initial_msg, initial_len);
    md5_final(&context, digest);
}

const char* md5_encode_str(const uint8_t *initial_msg, uint32_t initial_len) {
    static char ret[MD5_DIGEST_SIZE * 2 + 1];
    uint8_t md5[MD5_DIGEST_SIZE];
    md5_encode(initial_msg, initial_len, md5);
    char *p = ret;
    for(int i = 0; i < MD5_DIGEST_SIZE; i++) {
        snprintf(p, 3, "%02x", md5[i]);
        p += 2;
    }
    return ret;
}
