#ifndef STRTOD_MUSL_H
#define STRTOD_MUSL_H
#include <stddef.h>
/*
 * Correctly-rounded string->double / ->float, byte-identical to glibc for the
 * decimal path (and hex-float, inf, nan, subnormal, overflow/underflow).
 * Parses leading whitespace, optional sign, then one of:
 *   - decimal  D.DDD [e|E [sign] DDD]
 *   - hex      0xH.HHH [p|P [sign] DDD]
 *   - inf / infinity / nan / nan(n-char-seq)   (case-insensitive)
 * On success advances *endptr past the consumed text (== nptr if no conversion).
 * Sets errno=ERANGE on overflow/underflow (result ±HUGE_VAL or 0/denormal).
 * Respects the current C locale's decimal point only if trivial ('.'); default '.'.
 */
double ewok_strtod(const char *nptr, char **endptr);
float  ewok_strtof(const char *nptr, char **endptr);
#endif
