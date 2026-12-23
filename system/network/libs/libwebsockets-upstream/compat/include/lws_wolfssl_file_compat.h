#ifndef LWS_WOLFSSL_FILE_COMPAT_H
#define LWS_WOLFSSL_FILE_COMPAT_H
#include <wolfssl/ssl.h>
#include <stdlib.h>
#include <dirent.h>
#ifndef DT_SOCK
#define DT_SOCK 12
#endif
int scandir(const char *dirp, struct dirent ***namelist,
            int (*filter)(const struct dirent *),
            int (*compar)(const struct dirent **, const struct dirent **));
int alphasort(const struct dirent **a, const struct dirent **b);
long long atoll(const char *nptr);
#ifdef __cplusplus
extern "C" {
#endif
int SSL_CTX_use_certificate_chain_file(WOLFSSL_CTX *ctx, const char *file);
int SSL_CTX_use_PrivateKey_file(WOLFSSL_CTX *ctx, const char *file, int type);
int SSL_CTX_load_verify_locations(WOLFSSL_CTX *ctx, const char *CAfile,
                                  const char *CApath);
int lws_ewokos_ssl_recv(WOLFSSL *ssl, char *buf, int sz, void *ctx);
int lws_ewokos_ssl_send(WOLFSSL *ssl, char *buf, int sz, void *ctx);
#ifdef __cplusplus
}
#endif
#endif
