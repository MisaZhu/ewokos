#include <wchar.h>
#include <errno.h>
#include <limits.h>

/*
 * Wide-character string helpers, the wchar_t counterparts of the byte
 * string functions in this directory.  Like wcslen they clear the bar set
 * by <wchar.h>: no locale, no mbstate_t, no stdio - they only compare,
 * copy and search wchar_t elements (UTF-32 code units on EwokOS).
 *
 * Added for the CPython port: the interpreter's wchar_t configuration and
 * path handling (preconfig/initconfig/getpath/unicodeobject) calls this
 * family unconditionally.
 */

wchar_t *wcschr(const wchar_t *s, wchar_t c) {
    while (*s != (wchar_t)0) {
        if (*s == c)
            return (wchar_t *)s;
        ++s;
    }
    return (c == (wchar_t)0) ? (wchar_t *)s : NULL;
}

wchar_t *wcsrchr(const wchar_t *s, wchar_t c) {
    const wchar_t *last = NULL;

    for (;;) {
        if (*s == c)
            last = s;
        if (*s == (wchar_t)0)
            break;
        ++s;
    }
    return (wchar_t *)last;
}

int wcscmp(const wchar_t *a, const wchar_t *b) {
    while (*a != (wchar_t)0 && *a == *b) {
        ++a;
        ++b;
    }
    return (*a < *b) ? -1 : (*a > *b) ? 1 : 0;
}

int wcsncmp(const wchar_t *a, const wchar_t *b, size_t n) {
    while (n > 0) {
        if (*a != *b)
            return (*a < *b) ? -1 : 1;
        if (*a == (wchar_t)0)
            break;
        ++a;
        ++b;
        --n;
    }
    return 0;
}

wchar_t *wcscpy(wchar_t *dest, const wchar_t *src) {
    wchar_t *d = dest;

    while ((*d++ = *src++) != (wchar_t)0)
        ;
    return dest;
}

wchar_t *wcsncpy(wchar_t *dest, const wchar_t *src, size_t n) {
    size_t i = 0;

    while (i < n && src[i] != (wchar_t)0) {
        dest[i] = src[i];
        ++i;
    }
    while (i < n)
        dest[i++] = (wchar_t)0;
    return dest;
}

/*
 * wcstok keeps its scan position in *ptr (the C99 three-argument form);
 * there is no hidden static state, so it is reentrant by construction.
 */
wchar_t *wcstok(wchar_t *s, const wchar_t *delim, wchar_t **ptr) {
    wchar_t *tok;

    if (s == NULL)
        s = *ptr;
    if (s == NULL)
        return NULL;

    s += wcsspn(s, delim);
    if (*s == (wchar_t)0) {
        *ptr = NULL;
        return NULL;
    }
    tok = s;
    s = wcspbrk(s, delim);
    if (s == NULL) {
        *ptr = NULL;
    }
    else {
        *s = (wchar_t)0;
        *ptr = s + 1;
    }
    return tok;
}

size_t wcsspn(const wchar_t *s, const wchar_t *accept) {
    const wchar_t *p = s;

    while (*p != (wchar_t)0 && wcschr(accept, *p) != NULL)
        ++p;
    return (size_t)(p - s);
}

wchar_t *wcspbrk(const wchar_t *s, const wchar_t *accept) {
    while (*s != (wchar_t)0) {
        if (wcschr(accept, *s) != NULL)
            return (wchar_t *)s;
        ++s;
    }
    return NULL;
}

wchar_t *wmemchr(const wchar_t *s, wchar_t c, size_t n) {
    while (n > 0) {
        if (*s == c)
            return (wchar_t *)s;
        ++s;
        --n;
    }
    return NULL;
}

int wmemcmp(const wchar_t *a, const wchar_t *b, size_t n) {
    while (n > 0) {
        if (*a != *b)
            return (*a < *b) ? -1 : 1;
        ++a;
        ++b;
        --n;
    }
    return 0;
}

wchar_t *wmemcpy(wchar_t *dest, const wchar_t *src, size_t n) {
    size_t i;

    for (i = 0; i < n; i++)
        dest[i] = src[i];
    return dest;
}

wchar_t *wmemset(wchar_t *s, wchar_t c, size_t n) {
    size_t i;

    for (i = 0; i < n; i++)
        s[i] = c;
    return s;
}

/*
 * Wide-integer conversion.  Digits are ASCII regardless of locale (there
 * is only the C locale); base 0 honours 0x/0 prefixes.  Overflow saturates
 * to LONG_MAX/LONG_MIN (ULONG_MAX) with ERANGE, matching strtol semantics.
 */
static int wide_digit(wchar_t c) {
    if (c >= (wchar_t)'0' && c <= (wchar_t)'9')
        return (int)(c - (wchar_t)'0');
    if (c >= (wchar_t)'a' && c <= (wchar_t)'z')
        return (int)(c - (wchar_t)'a') + 10;
    if (c >= (wchar_t)'A' && c <= (wchar_t)'Z')
        return (int)(c - (wchar_t)'A') + 10;
    return -1;
}

static int wide_space(wchar_t c) {
    return c == (wchar_t)' ' || c == (wchar_t)'\t' || c == (wchar_t)'\n' ||
           c == (wchar_t)'\r' || c == (wchar_t)'\f' || c == (wchar_t)'\v';
}

static unsigned long wcstoul_core(const wchar_t *nptr, wchar_t **endptr,
                                  int base, int *neg) {
    const wchar_t *s = nptr;
    unsigned long acc = 0, cutoff;
    int any = 0, d;

    *neg = 0;
    while (wide_space(*s))
        ++s;
    if (*s == (wchar_t)'-' || *s == (wchar_t)'+') {
        *neg = (*s == (wchar_t)'-');
        ++s;
    }
    if ((base == 0 || base == 16) && s[0] == (wchar_t)'0' &&
            (s[1] == (wchar_t)'x' || s[1] == (wchar_t)'X') &&
            wide_digit(s[2]) >= 0 && wide_digit(s[2]) < 16) {
        s += 2;
        base = 16;
    }
    if (base == 0)
        base = (s[0] == (wchar_t)'0') ? 8 : 10;

    cutoff = ULONG_MAX / (unsigned long)base;
    while ((d = wide_digit(*s)) >= 0 && d < base) {
        if (any < 0 || acc > cutoff ||
                (acc == cutoff && (unsigned long)d > ULONG_MAX % (unsigned long)base)) {
            any = -1;
        }
        else {
            any = 1;
            acc = acc * (unsigned long)base + (unsigned long)d;
        }
        ++s;
    }
    if (any < 0) {
        acc = ULONG_MAX;
        errno = ERANGE;
    }
    if (endptr != NULL)
        *endptr = (wchar_t *)(any ? s : nptr);
    return acc;
}

unsigned long wcstoul(const wchar_t *nptr, wchar_t **endptr, int base) {
    int neg;
    unsigned long v;

    if (base < 0 || base == 1 || base > 36) {
        errno = EINVAL;
        if (endptr != NULL)
            *endptr = (wchar_t *)nptr;
        return 0;
    }
    v = wcstoul_core(nptr, endptr, base, &neg);
    return neg ? (unsigned long)(-(long)v) : v;
}

long wcstol(const wchar_t *nptr, wchar_t **endptr, int base) {
    int neg;
    unsigned long v;

    if (base < 0 || base == 1 || base > 36) {
        errno = EINVAL;
        if (endptr != NULL)
            *endptr = (wchar_t *)nptr;
        return 0;
    }
    v = wcstoul_core(nptr, endptr, base, &neg);
    if (neg) {
        if (v > (unsigned long)LONG_MAX + 1UL) {
            errno = ERANGE;
            return LONG_MIN;
        }
        return (v == (unsigned long)LONG_MAX + 1UL) ? LONG_MIN : -(long)v;
    }
    if (v > (unsigned long)LONG_MAX) {
        errno = ERANGE;
        return LONG_MAX;
    }
    return (long)v;
}