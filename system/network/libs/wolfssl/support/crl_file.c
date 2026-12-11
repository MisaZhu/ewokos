/* crl_file.c -- EwokOS port shim for the file-based CRL loader.
 *
 * The library is built with NO_FILESYSTEM, so upstream compiles out
 * wolfSSL_CertManagerLoadCRLFile() (src/ssl_certman.c).  lighttpd's native
 * mod_wolfssl still references it whenever ssl.cacert / CRL monitoring is
 * configured, so provide it here on top of the buffer API, which stays
 * available: read the file with libc stdio and hand the bytes to
 * wolfSSL_CertManagerLoadCRLBuffer().  Kept out of the vendored sources.
 */
#include <wolfssl/ssl.h>

#ifdef HAVE_CRL

#include <stdio.h>
#include <stdlib.h>

int wolfSSL_CertManagerLoadCRLFile(WOLFSSL_CERT_MANAGER* cm,
    const char* file, int type)
{
    FILE* f;
    long sz;
    unsigned char* buf;
    int ret;

    if (cm == NULL || file == NULL)
        return BAD_FUNC_ARG;

    f = fopen(file, "rb");
    if (f == NULL)
        return WOLFSSL_FATAL_ERROR;

    if (fseek(f, 0, SEEK_END) != 0 || (sz = ftell(f)) <= 0 ||
        fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return WOLFSSL_FATAL_ERROR;
    }

    buf = (unsigned char*)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(f);
        return WOLFSSL_FATAL_ERROR;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        return WOLFSSL_FATAL_ERROR;
    }
    fclose(f);

    ret = wolfSSL_CertManagerLoadCRLBuffer(cm, buf, sz, type);
    free(buf);
    return ret;
}

#endif /* HAVE_CRL */