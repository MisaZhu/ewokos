#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <ewoksys/md5.h>

static char* hex_digest(const uint8_t* d) {
    static char out[MD5_DIGEST_SIZE * 2 + 1];
    static const char* H = "0123456789abcdef";
    for(int i = 0; i < MD5_DIGEST_SIZE; i++) {
        out[i*2]   = H[(d[i] >> 4) & 0xF];
        out[i*2+1] = H[d[i] & 0xF];
    }
    out[MD5_DIGEST_SIZE * 2] = 0;
    return out;
}

int main(int argc, char* argv[]) {
    if(argc < 2)
        return -1;

    setbuf(stdout, NULL);

    /* If the argument names a readable file, hash its content
     * (binary-safe); otherwise hash the argument string itself. */
    int fd = open(argv[1], O_RDONLY);
    if(fd >= 0) {
        uint8_t digest[MD5_DIGEST_SIZE];
        int result = md5_encode_fd(fd, digest);
        close(fd);
        if(result != 0)
            return -1;
        printf("%s\n", hex_digest(digest));
        return 0;
    }

    const char* p = md5_encode_str((const uint8_t*)argv[1], strlen(argv[1]));
    printf("%s\n", p);
    return 0;
}
