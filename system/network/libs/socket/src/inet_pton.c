/*
 * Copyright (c) 1996-1999 by Internet Software Consortium.
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND INTERNET SOFTWARE CONSORTIUM DISCLAIMS
 * ALL WARRANTIES WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES
 * OF MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL INTERNET SOFTWARE
 * CONSORTIUM BE LIABLE FOR ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL
 * DAMAGES OR ANY DAMAGES WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR
 * PROFITS, WHETHER IN AN ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS
 * ACTION, ARISING OUT OF OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS
 * SOFTWARE.
 */

#include <sys/param.h>
#include <sys/types.h>
#include <sys/socket.h>

#include <netinet/in.h>
#include <arpa/inet.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>

static int inet_pton4 (const char *src, uint8_t *dst);
static int inet_pton6 (const char *src, uint8_t *dst);

int
inet_pton (int af, const char *src, void *dst)
{
    switch (af) {
    case AF_INET:
        return (inet_pton4(src, dst));
    case AF_INET6:
        /* Callers such as wolfSSL's MatchIPv6 hand us a whole
         * struct sockaddr_in6; the address lives in sin6_addr. */
        return (inet_pton6(src,
            (uint8_t *)&((struct sockaddr_in6 *)dst)->sin6_addr));
    default:
        errno = EAFNOSUPPORT;
        return (-1);
    }
}

static int
inet_pton4 (const char *src, uint8_t *dst)
{
    static const char digits[] = "0123456789";
    int saw_digit, octets, ch;
    uint8_t tmp[4], *tp;

    saw_digit = 0;
    octets = 0;
    *(tp = tmp) = 0;
    while ((ch = *src++) != '\0') {
        const char *pch;

        if ((pch = strchr(digits, ch)) != NULL) {
            unsigned int new_val = *tp * 10 + (pch - digits);

            if (new_val > 255) {
                return (0);
            }
            *tp = new_val;
            if (!saw_digit) {
                if (++octets > 4) {
                    return (0);
                }
                saw_digit = 1;
            }
        } else if (ch == '.' && saw_digit) {
            if (octets == 4) {
                return (0);
            }
            *++tp = 0;
            saw_digit = 0;
        } else {
            return (0);
        }
    }
    if (octets < 4) {
        return (0);
    }
    memcpy(dst, tmp, 4);
    return (1);
}

/* IPv6 presentation-to-network, ISC-style (public domain idiom).
 * dst points at a raw 16-byte address buffer (in6_addr). */
static int
inet_pton6 (const char *src, uint8_t *dst)
{
    static const char xdigits_l[] = "0123456789abcdef";
    static const char xdigits_u[] = "0123456789ABCDEF";
    uint8_t tmp[16], *tp, *endp, *colonp;
    const char *xdigits, *curtok;
    int ch, seen_xdigits;
    unsigned int val;

    memset((tp = tmp), '\0', sizeof(tmp));
    endp = tp + sizeof(tmp);
    colonp = NULL;
    /* Leading :: requires some special handling. */
    if (*src == ':') {
        if (*++src != ':') {
            return (0);
        }
    }
    curtok = src;
    seen_xdigits = 0;
    val = 0;
    while ((ch = *src++) != '\0') {
        const char *pch;

        if ((pch = strchr((xdigits = xdigits_l), ch)) == NULL) {
            pch = strchr((xdigits = xdigits_u), ch);
        }
        if (pch != NULL) {
            val <<= 4;
            val |= (pch - xdigits);
            if (val > 0xffff) {
                return (0);
            }
            seen_xdigits++;
            continue;
        }
        if (ch == ':') {
            curtok = src;
            if (!seen_xdigits) {
                if (colonp) {
                    return (0);
                }
                colonp = tp;
                continue;
            } else if (*src == '\0') {
                return (0);
            }
            if (tp + 2 > endp) {
                return (0);
            }
            *tp++ = (uint8_t) (val >> 8) & 0xff;
            *tp++ = (uint8_t) val & 0xff;
            seen_xdigits = 0;
            val = 0;
            continue;
        }
        if (ch == '.' && ((tp + 4) <= endp)) {
            /* Trailing IPv4 dotted quad, e.g. ::ffff:192.168.0.1 */
            if (inet_pton4(curtok, tp) > 0) {
                tp += 4;
                seen_xdigits = 0;
                break;
            }
        }
        return (0);
    }
    if (seen_xdigits) {
        if (tp + 2 > endp) {
            return (0);
        }
        *tp++ = (uint8_t) (val >> 8) & 0xff;
        *tp++ = (uint8_t) val & 0xff;
    }
    if (colonp != NULL) {
        /* Replace the :: gap with the right number of zero words. */
        const int n = (int)(tp - colonp);
        int i;

        if (tp == endp) {
            return (0);
        }
        for (i = 1; i <= n; i++) {
            endp[-i] = colonp[n - i];
            colonp[n - i] = 0;
        }
        tp = endp;
    }
    if (tp != endp) {
        return (0);
    }
    memcpy(dst, tmp, sizeof(tmp));
    return (1);
}