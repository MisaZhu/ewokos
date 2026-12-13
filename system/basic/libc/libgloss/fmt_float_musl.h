#ifndef FMT_FLOAT_MUSL_H
#define FMT_FLOAT_MUSL_H
#include <stddef.h>
/* Flags bitmask, mirror printf meaning */
#define EWF_ALT    1u   /* '#' */
#define EWF_ZERO   2u   /* '0' */
#define EWF_LEFT   4u   /* '-' */
#define EWF_PLUS   8u   /* '+' */
#define EWF_SPACE  16u  /* ' ' */
/*
 * Render `value` per one C printf float conversion INTO dst (NUL-terminated).
 *   conv : one of 'f','e','g','a'  (lowercase)
 *   upper: nonzero => uppercase result (for %F %E %G %A; only affects e/f letters,
 *          inf/nan casing)
 *   prec : precision; -1 means "unspecified" (musl default: 6 for f/e, 1 significant
 *          digit handling for g, shortest for a)
 *   width: minimum field width (0 = none)
 *   flags: EWF_* bitmask
 * Returns number of bytes written (excluding the NUL), or -1 if it would not fit
 * in dstsz. Output matches glibc for f/e/g except %#g at a rounding-carry
 * boundary (we follow musl/C99: '#' keeps trailing zeros). For 'a' only the
 * numeric value need match (hex-float spelling may differ).
 */
int ewok_fmt_float(char *dst, size_t dstsz, double value,
                   int conv, int upper, int prec, int width, unsigned flags);

/* Streaming form: calls emit(ctx, bytes, n) for each produced run; returns the
 * printf return value (bytes that would be written), or -1 on invalid conv. */
int ewok_fmt_float_emit(void (*emit)(void *ctx, const char *s, size_t n),
                        void *ctx, double value,
                        int conv, int upper, int prec, int width, unsigned flags);

#endif
