/*
 * fmt_float_musl.c -- correctly-rounded printf float formatting.
 *
 * Adapted from musl libc 1.2.4, src/stdio/vfprintf.c (fmt_fp and helpers).
 * musl is released under the MIT license:
 *
 *   Permission is hereby granted, free of charge, to any person obtaining a
 *   copy of this software and associated documentation files (the "Software"),
 *   to deal in the Software without restriction, including without limitation
 *   the rights to use, copy, modify, merge, publish, distribute, sublicense,
 *   and/or sell copies of the Software, and to permit persons to whom the
 *   Software is furnished to do so, subject to the following conditions:
 *   The above copyright notice and this permission notice shall be included in
 *   all copies or substantial portions of the Software.
 *
 * The big-integer arithmetic and rounding are kept faithful to musl so the
 * result is correctly rounded (byte-identical to glibc for f/e/g). Changes:
 * out()/pad() write into a bounds-checked caller buffer, and the double's
 * sign/inf/nan/frexp come straight from its IEEE-754 bits so the file needs
 * no libc beyond the freestanding headers.
 */

#include "fmt_float_musl.h"

#include <stddef.h>
#include <stdint.h>
#include <float.h>
#include <limits.h>

/* ---- printf flag bits (musl's internal representation) ---- */
#define ALT_FORM   (1U << ('#' - ' '))
#define ZERO_PAD   (1U << ('0' - ' '))
#define LEFT_ADJ   (1U << ('-' - ' '))
#define PAD_POS    (1U << (' ' - ' '))
#define MARK_POS   (1U << ('+' - ' '))

#ifndef MAX
#define MAX(a,b) ((a)>(b) ? (a) : (b))
#define MIN(a,b) ((a)<(b) ? (a) : (b))
#endif

/* Uppercase hex digits; only indices 0..15 are ever used. */
static const char xdigits[17] = "0123456789ABCDEF";

/* ---- tiny freestanding string helpers (avoid <string.h>) ---- */
static void ew_memset(char *p, char c, size_t n)
{
	while (n--) *p++ = c;
}

static void ew_memcpy(char *dst, const char *src, size_t n)
{
	while (n--) *dst++ = *src++;
}

/* Bounds-checked sink replacing musl's FILE* + out()/pad(). */
struct sink {
	char *dst;
	size_t cap;
	size_t len;
	int err;   /* set to 1 on overflow; sticky */
	/* Optional streaming target: when emit != NULL, sink_out hands each byte
	 * run to emit(ctx, ...) instead of copying into dst[cap]; cap is ignored
	 * and there is no fixed size limit (used by printf for any width). */
	void (*emit)(void *ctx, const char *s, size_t n);
	void *ctx;
};

/* Append l bytes from s; on overflow set err and stop. */
static void sink_out(struct sink *k, const char *s, size_t l)
{
	if (k->err) return;
	if (k->emit) {
		if (l) k->emit(k->ctx, s, l);
		k->len += l;
		return;
	}
	if (l > k->cap - k->len) { k->err = 1; return; }
	ew_memcpy(k->dst + k->len, s, l);
	k->len += l;
}

/* musl pad(): emit (w-l) copies of c unless left-justified or zero-padded. */
static void sink_pad(struct sink *k, char c, int w, int l, int fl)
{
	char pad[256];
	if (fl & (LEFT_ADJ | ZERO_PAD) || l >= w) return;
	l = w - l;
	ew_memset(pad, c, l > (int)sizeof pad ? sizeof pad : (size_t)l);
	for (; l >= (int)sizeof pad; l -= sizeof pad)
		sink_out(k, pad, sizeof pad);
	sink_out(k, pad, (size_t)l);
}

/*
 * frexp() for a finite, non-negative double, implemented from the IEEE bit
 * layout (so no <math.h>).  Returns m in [0.5,1) with x == m * 2^(*e).
 * Handles subnormals by scaling into the normal range first; exactly matches
 * musl's frexpl() result for a double value.
 */
static double d_frexp(double x, int *e)
{
	union { double d; uint64_t u; } v;
	int ee, bias = 0;

	v.d = x;
	ee = (int)((v.u >> 52) & 0x7ff);
	if (ee == 0) {                 /* zero or subnormal */
		if (x == 0.0) { *e = 0; return x; }
		v.d = x * 0x1p63;      /* exact: scale subnormal into normal range */
		ee = (int)((v.u >> 52) & 0x7ff);
		bias = 63;
	}
	*e = ee - 1022 - bias;
	/* Force biased exponent to 1022 => mantissa becomes 0.5 * 1.fraction. */
	v.u = (v.u & ~(0x7ffULL << 52)) | (1022ULL << 52);
	return v.d;
}

static char *fmt_u(uintmax_t x, char *s)
{
	unsigned long y;
	for (   ; x>ULONG_MAX; x/=10) *--s = '0' + x%10;
	for (y=x;           y; y/=10) *--s = '0' + y%10;
	return s;
}

/* fmt_fp, ported from musl 1.2.4. mag=|value|, neg=sign bit (covers -0.0),
 * clas: 0 finite / 1 inf / 2 nan, t=conversion letter (bit 0x20 = lower-case),
 * w=width, p=precision (-1 unspecified), fl=flag bitmask. */
static int fmt_fp(struct sink *k, double mag, int neg, int clas,
                  int w, int p, int fl, int t)
{
	uint32_t big[(LDBL_MANT_DIG+28)/29 + 1          /* mantissa expansion */
		+ (LDBL_MAX_EXP+LDBL_MANT_DIG+28+8)/9];     /* exponent expansion */
	uint32_t *a, *d, *r, *z;
	int e2=0, e, i, j, l;
	char buf[9+LDBL_MANT_DIG/4], *s;
	const char *prefix="-0X+0X 0X-0x+0x 0x";
	int pl;
	char ebuf0[3*sizeof(int)], *ebuf=&ebuf0[3*sizeof(int)], *estr=ebuf0;
	long double y;

	pl=1;
	if (!neg) {
		if (fl & MARK_POS)      prefix+=3;
		else if (fl & PAD_POS)  prefix+=6;
		else                    prefix++, pl=0;
	}

	if (clas) {
		char *s = (t&32)?"inf":"INF";
		if (clas==2) s=(t&32)?"nan":"NAN";
		sink_pad(k, ' ', w, 3+pl, fl&~ZERO_PAD);
		sink_out(k, prefix, pl);
		sink_out(k, s, 3);
		sink_pad(k, ' ', w, 3+pl, fl^LEFT_ADJ);
		return MAX(w, 3+pl);
	}

	y = (long double)d_frexp(mag, &e2) * 2;
	if (y) e2--;

	if ((t|32)=='a') {
		long double round = 8.0;
		int re;

		if (t&32) prefix += 9;
		pl += 2;

		if (p<0 || p>=LDBL_MANT_DIG/4-1) re=0;
		else re=LDBL_MANT_DIG/4-1-p;

		if (re) {
			round *= (long double)(1uL<<(LDBL_MANT_DIG%4));
			while (re--) round*=16;
			if (*prefix=='-') {
				y=-y;
				y-=round;
				y+=round;
				y=-y;
			} else {
				y+=round;
				y-=round;
			}
		}

		estr=fmt_u(e2<0 ? -e2 : e2, ebuf);
		if (estr==ebuf) *--estr='0';
		*--estr = (e2<0 ? '-' : '+');
		*--estr = t+('p'-'a');

		s=buf;
		do {
			int x=y;
			*s++=xdigits[x]|(t&32);
			y=16*(y-x);
			if (s-buf==1 && (y||p>0||(fl&ALT_FORM))) *s++='.';
		} while (y);

		if (p > INT_MAX-2-(ebuf-estr)-pl)
			return -1;
		if (p && s-buf-2 < p)
			l = (p+2) + (int)(ebuf-estr);
		else
			l = (int)(s-buf) + (int)(ebuf-estr);

		sink_pad(k, ' ', w, pl+l, fl);
		sink_out(k, prefix, pl);
		sink_pad(k, '0', w, pl+l, fl^ZERO_PAD);
		sink_out(k, buf, s-buf);
		sink_pad(k, '0', l-(int)(ebuf-estr)-(int)(s-buf), 0, 0);
		sink_out(k, estr, ebuf-estr);
		sink_pad(k, ' ', w, pl+l, fl^LEFT_ADJ);
		return MAX(w, pl+l);
	}
	if (p<0) p=6;

	if (y) y *= 0x1p28, e2-=28;

	if (e2<0) a=r=z=big;
	else a=r=z=big+sizeof(big)/sizeof(*big) - LDBL_MANT_DIG - 1;

	do {
		*z = y;
		y = 1000000000*(y-*z++);
	} while (y);

	while (e2>0) {
		uint32_t carry=0;
		int sh=MIN(29,e2);
		for (d=z-1; d>=a; d--) {
			uint64_t x = ((uint64_t)*d<<sh)+carry;
			*d = x % 1000000000;
			carry = x / 1000000000;
		}
		if (carry) *--a = carry;
		while (z>a && !z[-1]) z--;
		e2-=sh;
	}
	while (e2<0) {
		uint32_t carry=0, *b;
		int sh=MIN(9,-e2), need=1+(p+LDBL_MANT_DIG/3U+8)/9;
		for (d=a; d<z; d++) {
			uint32_t rm = *d & ((1u<<sh)-1);
			*d = (*d>>sh) + carry;
			carry = (1000000000>>sh) * rm;
		}
		if (!*a) a++;
		if (carry) *z++ = carry;
		/* Avoid (slow!) computation past requested precision */
		b = (t|32)=='f' ? r : a;
		if (z-b > need) z = b+need;
		e2+=sh;
	}

	if (a<z) for (i=10, e=9*(int)(r-a); *a>=(uint32_t)i; i*=10, e++);
	else e=0;

	/* Perform rounding: j is precision after the radix (possibly neg) */
	j = p - ((t|32)!='f')*e - ((t|32)=='g' && p);
	if (j < 9*(int)(z-r-1)) {
		uint32_t x;
		/* We avoid C's broken division of negative numbers */
		d = r + 1 + ((j+9*LDBL_MAX_EXP)/9 - LDBL_MAX_EXP);
		j += 9*LDBL_MAX_EXP;
		j %= 9;
		for (i=10, j++; j<9; i*=10, j++);
		x = *d % (uint32_t)i;
		/* Are there any significant digits past j? */
		if (x || d+1!=z) {
			long double round = 2/LDBL_EPSILON;
			long double small;
			if ((*d/(uint32_t)i & 1) ||
			    (i==1000000000 && d>a && (d[-1]&1)))
				round += 2;
			if (x < (uint32_t)i/2) small=0x0.8p0;
			else if (x == (uint32_t)i/2 && d+1==z) small=0x1.0p0;
			else small=0x1.8p0;
			if (pl && *prefix=='-') round*=-1, small*=-1;
			*d -= x;
			/* Decide whether to round by probing round+small */
			if (round+small != round) {
				*d = *d + (uint32_t)i;
				while (*d > 999999999) {
					*d--=0;
					if (d<a) *--a=0;
					(*d)++;
				}
				for (i=10, e=9*(int)(r-a); *a>=(uint32_t)i; i*=10, e++);
			}
		}
		if (z>d+1) z=d+1;
	}
	for (; z>a && !z[-1]; z--);

	/* %#g keeps trailing zeros per C99 (musl), e.g. %.2g of 99.95 -> "1.0e+02";
	 * glibc prints "1.e+02". The rounded value is identical. */

	if ((t|32)=='g') {
		if (!p) p++;
		if (p>e && e>=-4) {
			t--;
			p-=e+1;
		} else {
			t-=2;
			p--;
		}
		if (!(fl&ALT_FORM)) {
			/* Count trailing zeros in last place */
			if (z>a && z[-1]) for (i=10, j=0; z[-1]%i==0; i*=10, j++);
			else j=9;
			if ((t|32)=='f')
				p = MIN(p,MAX(0,9*(int)(z-r-1)-j));
			else
				p = MIN(p,MAX(0,9*(int)(z-r-1)+e-j));
		}
	}
	if (p > INT_MAX-1-(p || (fl&ALT_FORM)))
		return -1;
	l = 1 + p + (p || (fl&ALT_FORM));
	if ((t|32)=='f') {
		if (e > INT_MAX-l) return -1;
		if (e>0) l+=e;
	} else {
		estr=fmt_u(e<0 ? -e : e, ebuf);
		while(ebuf-estr<2) *--estr='0';
		*--estr = (e<0 ? '-' : '+');
		*--estr = t;
		if (ebuf-estr > INT_MAX-l) return -1;
		l += (int)(ebuf-estr);
	}

	if (l > INT_MAX-pl) return -1;
	sink_pad(k, ' ', w, pl+l, fl);
	sink_out(k, prefix, pl);
	sink_pad(k, '0', w, pl+l, fl^ZERO_PAD);

	if ((t|32)=='f') {
		if (a>r) a=r;
		for (d=a; d<=r; d++) {
			char *s = fmt_u(*d, buf+9);
			if (d!=a) while (s>buf) *--s='0';
			else if (s==buf+9) *--s='0';
			sink_out(k, s, buf+9-s);
		}
		if (p || (fl&ALT_FORM)) sink_out(k, ".", 1);
		for (; d<z && p>0; d++, p-=9) {
			char *s = fmt_u(*d, buf+9);
			while (s>buf) *--s='0';
			sink_out(k, s, MIN(9,p));
		}
		sink_pad(k, '0', p+9, 9, 0);
	} else {
		if (z<=a) z=a+1;
		for (d=a; d<z && p>=0; d++) {
			char *s = fmt_u(*d, buf+9);
			if (s==buf+9) *--s='0';
			if (d!=a) while (s>buf) *--s='0';
			else {
				sink_out(k, s++, 1);
				if (p>0||(fl&ALT_FORM)) sink_out(k, ".", 1);
			}
			sink_out(k, s, MIN((size_t)(buf+9-s), (size_t)p));
			p -= (int)(buf+9-s);
		}
		sink_pad(k, '0', p+18, 18, 0);
		sink_out(k, estr, ebuf-estr);
	}

	sink_pad(k, ' ', w, pl+l, fl^LEFT_ADJ);

	return MAX(w, pl+l);
}

int ewok_fmt_float(char *dst, size_t dstsz, double value,
                   int conv, int upper, int prec, int width, unsigned flags)
{
	struct sink k;
	union { double d; uint64_t u; } uv;
	int fl = 0;
	int t, neg, clas, ee, r;
	double mag;

	if (!dst || dstsz == 0) return -1;

	switch (conv) {
	case 'f': case 'e': case 'g': case 'a':
		break;
	default:
		return -1;
	}

	/* Translate public EWF_* flag bits to musl's internal flag bits. */
	if (flags & EWF_ALT)   fl |= ALT_FORM;
	if (flags & EWF_ZERO)  fl |= ZERO_PAD;
	if (flags & EWF_LEFT)  fl |= LEFT_ADJ;
	if (flags & EWF_PLUS)  fl |= MARK_POS;
	if (flags & EWF_SPACE) fl |= PAD_POS;

	/* '-' defeats '0' (musl printf_core does this before calling fmt_fp). */
	if (fl & LEFT_ADJ) fl &= ~ZERO_PAD;

	/* Classify the double from its bits: sign, inf, nan, and |value|. */
	uv.d = value;
	neg  = (int)((uv.u >> 63) & 1);
	ee   = (int)((uv.u >> 52) & 0x7ff);
	clas = (ee == 0x7ff) ? (((uv.u & 0xfffffffffffffULL) != 0) ? 2 : 1) : 0;
	uv.u &= ~(1ULL << 63);          /* magnitude (inf/nan handled early) */
	mag = uv.d;

	/* musl keeps case in bit 0x20 of the conversion letter (set = lowercase),
	 * so uppercase clears it; 'e'->'E' also selects 'E'/'P' and INF/NAN. */
	t = upper ? (conv & ~32) : conv;

	k.dst = dst;
	k.cap = dstsz - 1;   /* reserve room for NUL */
	k.len = 0;
	k.err = 0;
	k.emit = 0;
	k.ctx = 0;

	r = fmt_fp(&k, mag, neg, clas, width, prec, fl, t);
	if (r < 0 || k.err) return -1;

	dst[k.len] = '\0';
	return (int)k.len;
}

/* Streaming variant: hand each output run to emit(), so any width/precision is
 * safe with no heap or a large caller buffer. Returns the byte count, or -1. */
int ewok_fmt_float_emit(void (*emit)(void *ctx, const char *s, size_t n),
                        void *ctx, double value,
                        int conv, int upper, int prec, int width, unsigned flags)
{
	struct sink k;
	union { double d; uint64_t u; } uv;
	int fl = 0;
	int t, neg, clas, ee;

	if (!emit) return -1;
	switch (conv) {
	case 'f': case 'e': case 'g': case 'a':
		break;
	default:
		return -1;
	}

	if (flags & EWF_ALT)   fl |= ALT_FORM;
	if (flags & EWF_ZERO)  fl |= ZERO_PAD;
	if (flags & EWF_LEFT)  fl |= LEFT_ADJ;
	if (flags & EWF_PLUS)  fl |= MARK_POS;
	if (flags & EWF_SPACE) fl |= PAD_POS;
	if (fl & LEFT_ADJ) fl &= ~ZERO_PAD;
	t = upper ? (conv & ~32) : conv;

	uv.d = value;
	neg  = (int)((uv.u >> 63) & 1);
	ee   = (int)((uv.u >> 52) & 0x7ff);
	clas = (ee == 0x7ff) ? (((uv.u & 0xfffffffffffffULL) != 0) ? 2 : 1) : 0;
	uv.u &= ~(1ULL << 63);

	k.dst = 0; k.cap = 0; k.len = 0; k.err = 0;
	k.emit = emit; k.ctx = ctx;

	return fmt_fp(&k, uv.d, neg, clas, width, prec, fl, t);
}
