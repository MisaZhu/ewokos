#include <ewoksys/mstr.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>

#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif


/** str functions.-----------------------------*/

#define STR_BUF 32
#define STATIC_STR_MAX 64

static int str_ensure_capacity(str_t* str, uint32_t needed) {
    char* new_buf;
    uint32_t new_size;

    if(str == NULL) {
        errno = EINVAL;
        return -1;
    }

    if(needed == 0)
        needed = 1;

    if(str->cstr != NULL && str->max > needed)
        return 0;

    new_size = needed + STR_BUF;
    new_buf = str->cstr == NULL ? (char*)malloc(new_size) : (char*)realloc(str->cstr, new_size);
    if(new_buf == NULL) {
        errno = ENOMEM;
        return -1;
    }

    str->cstr = new_buf;
    str->max = new_size;
    return 0;
}

void *memchr(const void *s, int c, size_t n) {
    const unsigned char *p = (const unsigned char *)s;
    unsigned char ch = (unsigned char)c;

    if (n == 0) {
        return NULL;
    }
#if defined(__x86_64__)
    /* Align with a short byte scan, then test 8 bytes per load. Every
       aligned qword stays within one page, so no out-of-bounds fault. */
    while (n > 0 && (((uintptr_t)p) & 7u) != 0) {
        if (*p == ch) {
            return (void *)p;
        }
        p++;
        n--;
    }
    const uint64_t ones = 0x0101010101010101ULL;
    const uint64_t highs = 0x8080808080808080ULL;
    uint64_t pat = ones * (uint64_t)ch;
    while (n >= 8) {
        uint64_t v;
        __asm__ __volatile__("movq (%1), %0" : "=r"(v) : "r"(p) : "memory");
        uint64_t x = v ^ pat;
        if (((x - ones) & ~x & highs) != 0) {
            for (int i = 0; i < 8; i++) {
                if (p[i] == ch) {
                    return (void *)(p + i);
                }
            }
        }
        p += 8;
        n -= 8;
    }
    while (n > 0) {
        if (*p == ch) {
            return (void *)p;
        }
        p++;
        n--;
    }
    return NULL;
#else
    for (size_t i = 0; i < n; ++i) {
        if (p[i] == ch) {
            return (void *)(p + i);
        }
    }
    return NULL;
#endif
}

char *strerror(int errnum) {
    switch (errnum) {
    case 0:
        return "success";
    case EPERM:
        return "operation not permitted";
    case ENOENT:
        return "no such file or directory";
    case EAGAIN:
        return "resource temporarily unavailable";
    case ENOMEM:
        return "not enough memory";
    case EBUSY:
        return "device or resource busy";
    case EEXIST:
        return "file exists";
    case ENOTEMPTY:
        return "directory not empty";
    case EINVAL:
        return "invalid argument";
    case ERANGE:
        return "result out of range";
    case ETIMEDOUT:
        return "timed out";
    /*
     * Full coverage of the libewoksys errno enum plus the socket aliases.
     * Without these, every I/O / socket failure (EPIPE, ECONNRESET, EIO,
     * EBADF, ...) fell through to "unknown error", masking the real cause
     * in diagnostics such as sshd's "write failed: unknown error (errno=14)"
     * (14 == EPIPE). Aliases that share a value with an existing case
     * (EWOULDBLOCK==EAGAIN, EDEADLOCK==EDEADLK, ENOTSUP==EOPNOTSUPP) are
     * intentionally omitted to avoid duplicate case labels.
     */
    case EIO:
        return "input/output error";
    case EBADF:
        return "bad file descriptor";
    case EINTR:
        return "interrupted system call";
    case EPIPE:
        return "broken pipe";
    case E2BIG:
        return "argument list too long";
    case EACCES:
        return "permission denied";
    case ECHILD:
        return "no child processes";
    case EDEADLK:
        return "resource deadlock avoided";
    case EFAULT:
        return "bad address";
    case EMFILE:
        return "too many open files";
    case EMLINK:
        return "too many links";
    case ENAMETOOLONG:
        return "file name too long";
    case ENFILE:
        return "too many open files in system";
    case ENODEV:
        return "no such device";
    case ENOEXEC:
        return "exec format error";
    case ENOLCK:
        return "no locks available";
    case ENOSYS:
        return "function not implemented";
    case ENOSPC:
        return "no space left on device";
    case ENOTTY:
        return "inappropriate ioctl for device";
    case EISDIR:
        return "is a directory";
    case ENOTDIR:
        return "not a directory";
    case ENXIO:
        return "no such device or address";
    case ESRCH:
        return "no such process";
    case EILSEQ:
        return "illegal byte sequence";
    case EFBIG:
        return "file too large";
    case EROFS:
        return "read-only file system";
    case ESPIPE:
        return "illegal seek";
    case EXDEV:
        return "cross-device link";
    case EDOM:
        return "numerical argument out of domain";
    case ENOMSG:
        return "no message of desired type";
    case ENODATA:
        return "no data available";
    case EOVERFLOW:
        return "value too large for defined data type";
    case EMSGSIZE:
        return "message too long";
    case EPROTOTYPE:
        return "protocol wrong type for socket";
    case ENOPROTOOPT:
        return "protocol not available";
    case EPROTONOSUPPORT:
        return "protocol not supported";
    case ESOCKTNOSUPPORT:
        return "socket type not supported";
    case EOPNOTSUPP:
        return "operation not supported";
    case EPFNOSUPPORT:
        return "protocol family not supported";
    case EAFNOSUPPORT:
        return "address family not supported";
    case EADDRINUSE:
        return "address already in use";
    case EADDRNOTAVAIL:
        return "cannot assign requested address";
    case ENETDOWN:
        return "network is down";
    case ENETUNREACH:
        return "network is unreachable";
    case ENETRESET:
        return "network dropped connection on reset";
    case ECONNABORTED:
        return "software caused connection abort";
    case ECONNRESET:
        return "connection reset by peer";
    case ENOBUFS:
        return "no buffer space available";
    case EISCONN:
        return "transport endpoint is already connected";
    case ENOTCONN:
        return "transport endpoint is not connected";
    case ESHUTDOWN:
        return "cannot send after transport endpoint shutdown";
    case ETOOMANYREFS:
        return "too many references";
    case EHOSTDOWN:
        return "host is down";
    case EHOSTUNREACH:
        return "no route to host";
    case EALREADY:
        return "operation already in progress";
    case EINPROGRESS:
        return "operation now in progress";
    case ESTALE:
        return "stale file handle";
    case ECANCELED:
        return "operation canceled";
    default:
        return "unknown error";
    }
}

void str_reset(str_t* str) {
    if(str == NULL) {
        errno = EINVAL;
        return;
    }
    if(str->cstr == NULL || str->max == 0) {
        if(str_ensure_capacity(str, 1) != 0) {
            str->max = 0;
            str->len = 0;	
            return;
        }
    }
    str->cstr[0] = 0;
    str->len = 0;	
}

char* str_detach(str_t* str) {
    char* ret = str->cstr;
    str->cstr = NULL;
    str_free(str);
    return ret;
}

char* str_ncpy(str_t* str, const char* src, uint32_t l) {
    if(str == NULL) {
        errno = EINVAL;
        return NULL;
    }
    if(src == NULL || src[0] == 0 || l == 0) {
        str_reset(str);
        return str->cstr;
    }

    uint32_t len = (uint32_t)strlen(src);
    if(len > l)
        len = l;
    len++;

    if(str_ensure_capacity(str, len) != 0)
        return NULL;
    len--;

    strncpy(str->cstr, src, len);
    str->cstr[len] = 0;
    str->len = len;
    return str->cstr;
}

char* str_cpy(str_t* str, const char* src) {
    return str_ncpy(str, src, 0x0FFFF);
}

str_t* str_new(const char* s) {
    str_t* ret = (str_t*)malloc(sizeof(str_t));
    if(ret == NULL)
        return NULL;
    ret->cstr = NULL;
    ret->max = 0;
    ret->len = 0;
    if(str_cpy(ret, s) == NULL && s != NULL && s[0] != 0) {
        str_free(ret);
        return NULL;
    }
    return ret;
}

str_t* str_new_by_size(uint32_t sz) {
    str_t* ret = (str_t*)malloc(sizeof(str_t));
    if(ret == NULL)
        return NULL;
    ret->len = 0;

    ret->cstr = (char*)malloc(sz);
    if(ret->cstr == NULL) {
        ret->max = 0;
        return ret;
    }

    ret->max = sz;
    ret->cstr[0] = 0;
    return ret;
}

char* str_add(str_t* str, const char* src) {
    if(str == NULL) {
        errno = EINVAL;
        return NULL;
    }
    if(src == NULL || src[0] == 0) {
        return str->cstr;
    }

    uint32_t len = (uint32_t)strlen(src);
    uint32_t new_size = str->len + len + 1;
    if(str_ensure_capacity(str, new_size) != 0)
        return NULL;

    strcpy(str->cstr + str->len, src);
    str->len = str->len + len;
    str->cstr[str->len] = 0;
    return str->cstr;
}

char* str_addc(str_t* str, char c) {
    if(str == NULL) {
        errno = EINVAL;
        return NULL;
    }
    if(c == 0) {
        str->cstr[str->len] = 0;
        return str->cstr;
    }

    uint32_t new_size = str->len + 1;
    if(str_ensure_capacity(str, new_size + 1) != 0)
        return NULL;

    str->cstr[str->len] = c;
    str->len++;
    str->cstr[str->len] = 0;
    return str->cstr;
}

char* str_addc_int(str_t* str, int i, int base) {
    return str_add(str, str_from_int(i, base));
}

char* str_addc_float(str_t* str, float f) {
    return str_add(str, str_from_float(f));
}

void str_free(str_t* str) {
    if(str == NULL)
        return;

    if(str->cstr != NULL) {
        free(str->cstr);
    }
    free(str);
}

static char _str_result[STATIC_STR_MAX+1];

const char* str_from_int(int value, int base) {
    // check that the base if valid
    if (base < 2 || base > 36) 
            base = 10;

    char* ptr = _str_result, *ptr1 = _str_result, tmp_char;
    int tmp_value;

    do {
        tmp_value = value;
        value = (value / base);
        *ptr++ = "zyxwvutsrqponmlkjihgfedcba9876543210123456789abcdefghijklmnopqrstuvwxyz" [35 + (tmp_value - value * base)];
    } while ( value );

    // Apply negative sign
    if (tmp_value < 0) *ptr++ = '-';
    *ptr-- = '\0';
    while (ptr1 < ptr) {
        tmp_char = *ptr;
        *ptr--= *ptr1;
        *ptr1++ = tmp_char;
    }
    return _str_result;
}

const char* str_from_bool(bool b) {
    return b ? "true":"false";
}

const char* str_from_float(float i) {
    /*M_FLOAT gate removed: it was never defined anywhere, so every float
      (e.g. tinyjson's hidpi_scale) serialized as "0.0". The platform
      snprintf (libgloss compat.c) implements %f on all targets.*/
    snprintf(_str_result, STATIC_STR_MAX-1, "%f", i);
    return _str_result;
}

int str_to_int(const char* str) {
    int i = 0;
    if(strstr(str, "0x") != NULL ||
            strstr(str, "0x") != NULL)
        i = (int)strtoul(str, NULL, 16);
    else
        i = (int)strtoul(str, NULL,  10);
    return i;
}

bool str_to_bool(const char* str) {
    if(strcmp(str, "true") == 0 ||
            strcmp(str, "TRUE") == 0)
        return true;
    return false;
}

float str_to_float(const char* str) {
    return atof(str);
}

int str_to(const char* str, char c, str_t* res, uint8_t skipspace) {
    int i = 0;
    if(res != NULL)
        str_reset(res);

    if(skipspace != 0) {
        while(1) {
            char offc = str[i]; 
            if(offc == 0) //the end of str
                return -1;
            if(offc != ' ' && offc != '\t')
                break;
            i++;
        }
    }

    while(1) {
        char offc = str[i]; 
        if(offc == 0) //the end of str
            return -1;
        if(offc == c) 
            break;
        else if(res != NULL)
            str_addc(res, offc);
        i++;
    }

    if(skipspace != 0 && res != NULL) {
        int j = res->len - 1;
        while(j >= 0) {
            char c = res->cstr[j];
            if(c == ' ' || c == '\t')
                res->cstr[j] = 0;
            else {
                res->len = j+1;
                break;
            }
            j--;
        }
    }

    return i;
}

/*
static void outc(char c, void* p) {
    str_t* buf = (str_t*)p;
    str_addc(buf, c);
}

str_t* str_format(str_t* str, const char *format, ...) {
    str_reset(str);
    va_list ap;
    va_start(ap, format);
    vprintf(outc, str, format, ap);
    va_end(ap);
    return str;
}

str_t* str_format_new(const char *format, ...) {
    str_t* str = str_new(NULL);
    va_list ap;
    va_start(ap, format);
    vprintf(outc, str, format, ap);
    va_end(ap);
    return str;
}
*/

#ifdef __cplusplus
}
#endif
