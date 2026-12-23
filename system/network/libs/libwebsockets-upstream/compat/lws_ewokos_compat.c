#include <errno.h>
#include <grp.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>

#include <wolfssl/ssl.h>
#include <wolfssl/wolfcrypt/random.h>
#include <wolfssl/wolfcrypt/sha.h>

/*
 * These platform shims are weak so a consumer that already provides its own
 * EwokOS stubs (txiki.js does) can override them without a duplicate-symbol
 * link failure.  The standalone lws tests link this file alone and still get
 * the fallbacks.
 */
__attribute__((weak)) long long atoll(const char *nptr) {
    return strtoll(nptr, NULL, 10);
}

__attribute__((weak)) void syslog(int priority, const char *format, ...) {
    (void)priority;
    (void)format;
}

__attribute__((weak)) int initgroups(const char *user, gid_t group) {
    (void)user;
    (void)group;
    return -1;
}

__attribute__((weak)) int setgroups(size_t size, const gid_t *list) {
    (void)size;
    (void)list;
    return -1;
}

__attribute__((weak)) int getifaddrs(struct ifaddrs **ifap) {
    if (ifap != NULL)
        *ifap = NULL;
    errno = ENOSYS;
    return -1;
}

__attribute__((weak)) void freeifaddrs(struct ifaddrs *ifa) {
    (void)ifa;
}

__attribute__((weak)) unsigned int if_nametoindex(const char *ifname) {
    (void)ifname;
    return 0;
}

__attribute__((weak)) int scandir(const char *dirp, struct dirent ***namelist,
            int (*filter)(const struct dirent *),
            int (*compar)(const struct dirent **, const struct dirent **)) {
    (void)dirp;
    (void)namelist;
    (void)filter;
    (void)compar;
    errno = ENOSYS;
    return -1;
}

__attribute__((weak)) int alphasort(const struct dirent **a, const struct dirent **b) {
    return strcoll((*a)->d_name, (*b)->d_name);
}

static int read_file(const char *path, unsigned char **out, long *out_len) {
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return -1;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return -1;
    }
    long len = ftell(f);
    if (len <= 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return -1;
    }
    unsigned char *buf = malloc((size_t)len);
    if (buf == NULL) {
        fclose(f);
        return -1;
    }
    size_t n = fread(buf, 1, (size_t)len, f);
    fclose(f);
    if (n != (size_t)len) {
        free(buf);
        return -1;
    }
    *out = buf;
    *out_len = len;
    return 0;
}

int SSL_CTX_use_certificate_chain_file(WOLFSSL_CTX *ctx, const char *file) {
    unsigned char *buf;
    long len;
    if (read_file(file, &buf, &len) != 0)
        return 0;
    int r = wolfSSL_CTX_use_certificate_chain_buffer(ctx, buf, (long)len);
    free(buf);
    return r;
}

int SSL_CTX_use_PrivateKey_file(WOLFSSL_CTX *ctx, const char *file, int type) {
    unsigned char *buf;
    long len;
    (void)type;
    if (read_file(file, &buf, &len) != 0)
        return 0;
    int r = wolfSSL_CTX_use_PrivateKey_buffer(ctx, buf, (long)len,
                                              WOLFSSL_FILETYPE_PEM);
    free(buf);
    return r;
}

int SSL_CTX_load_verify_locations(WOLFSSL_CTX *ctx, const char *CAfile,
                                  const char *CApath) {
    unsigned char *buf;
    long len;
    (void)CApath;
    if (CAfile == NULL || read_file(CAfile, &buf, &len) != 0)
        return 0;
    int r = wolfSSL_CTX_load_verify_buffer(ctx, buf, (long)len,
                                           WOLFSSL_FILETYPE_PEM);
    free(buf);
    return r;
}

/* EwokOS socket I/O for wolfSSL.  lws uses SSL_set_fd() on this build
 * because WOLFSSL_USER_IO removes wolfSSL's socket BIO. */
int lws_ewokos_ssl_recv(WOLFSSL *ssl, char *buf, int sz, void *ctx) {
    int fd = *(int *)ctx;
    (void)ssl;
    for (;;) {
        int n = (int)recv(fd, buf, (size_t)sz, 0);
        if (n > 0)
            return n;
        if (n == 0)
            return WOLFSSL_CBIO_ERR_CONN_CLOSE;
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return WOLFSSL_CBIO_ERR_WANT_READ;
        return WOLFSSL_CBIO_ERR_GENERAL;
    }
}

int lws_ewokos_ssl_send(WOLFSSL *ssl, char *buf, int sz, void *ctx) {
    int fd = *(int *)ctx;
    (void)ssl;
    for (;;) {
        int n = (int)send(fd, buf, (size_t)sz, 0);
        if (n >= 0)
            return n == 0 ? WOLFSSL_CBIO_ERR_WANT_WRITE : n;
        if (errno == EINTR)
            continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return WOLFSSL_CBIO_ERR_WANT_WRITE;
        return WOLFSSL_CBIO_ERR_GENERAL;
    }
}

/* The built-in lws SHA-1 is not reliable on EwokOS; use wolfSSL's, which is
 * already used successfully by the native fetch/WebSocket stack. */
unsigned char *lws_SHA1(const unsigned char *d, size_t n, unsigned char *md) {
    wc_Sha sha;

    if (wc_InitSha(&sha) != 0)
        return NULL;
    if (wc_ShaUpdate(&sha, d, (word32)n) != 0) {
        wc_ShaFree(&sha);
        return NULL;
    }
    if (wc_ShaFinal(&sha, md) != 0) {
        wc_ShaFree(&sha);
        return NULL;
    }
    wc_ShaFree(&sha);
    return md;
}

/* lws has no /dev/urandom on EwokOS; wolfSSL owns the entropy source. */
int lws_ewokos_get_random(void *buf, size_t len) {
    static WC_RNG rng;
    static int ready;
    if (!ready) {
        if (wc_InitRng(&rng) != 0)
            return 0;
        ready = 1;
    }
    return wc_RNG_GenerateBlock(&rng, (byte *)buf, (word32)len) == 0
               ? (int)len : 0;
}
