#ifndef EWOKOS_LIBC_MATH_H
#define EWOKOS_LIBC_MATH_H

#ifndef __ASSEMBLER__

#ifdef __cplusplus
extern "C" {
#endif

#define HUGE_VAL (__builtin_huge_val())
#define INFINITY (__builtin_inff())
#define NAN (__builtin_nanf(""))
#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf_sign(x)
#define isfinite(x) __builtin_isfinite(x)
/* C99 7.12.3.6 signbit: nonzero when x carries the sign bit (-0, -inf and
   negative NaN included), which a plain x < 0 comparison misses.  The
   type-generic builtin covers float/double/long double from one name and
   expands inline; without this macro a C caller emits an external `signbit`
   call that nothing links, because openlibm only exports __signbit* behind
   its own openlibm_math.h macro.  <cmath> undefines this and substitutes
   typed std::signbit overloads, same as isnan/isinf/isfinite above. */
#define signbit(x) __builtin_signbit(x)

/* C99 7.12.3.1 classification.  The five FP_* values are the category numbers
   fpclassify returns; C99 only requires that they be distinct integer constant
   expressions, but these match newlib's (math.h:190-194) so that object code
   and any third-party source written against the toolchain's headers agree on
   the numbers.

   The macro form is used because fpclassify has to work for float, double and
   long double from a single name, exactly as isnan/isinf/isfinite above do.
   Note __builtin_fpclassify's argument order is (nan, infinite, normal,
   subnormal, zero, x) - not the FP_* declaration order - and getting it wrong
   silently misclassifies rather than failing to compile.

   <cmath> undefines this macro and replaces it with typed inline overloads,
   the same arrangement it already uses for isnan/isinf/isfinite: leaving the
   macro live would expand a caller's std::fpclassify(x) into
   std::__builtin_fpclassify(...) and fail. */
#ifndef FP_NAN
#define FP_NAN       0
#endif
#ifndef FP_INFINITE
#define FP_INFINITE  1
#endif
#ifndef FP_ZERO
#define FP_ZERO      2
#endif
#ifndef FP_SUBNORMAL
#define FP_SUBNORMAL 3
#endif
#ifndef FP_NORMAL
#define FP_NORMAL    4
#endif
#define fpclassify(x) __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, \
                                           FP_SUBNORMAL, FP_ZERO, (x))

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline double fabs(double x) {
	return __builtin_fabs(x);
}

static inline float fabsf(float x) {
	return __builtin_fabsf(x);
}

static inline long double fabsl(long double x) {
	return __builtin_fabsl(x);
}

/* sqrt/sqrtf 必须是普通声明:同名 static inline 包 __builtin 时,
 * clang 的 errno 回退路径会递归解析到自身,把 x>=0 折叠成 NaN 常量 */
double sqrt(double x);
float sqrtf(float x);

double sin(double x);
float sinf(float x);
double cos(double x);
float cosf(float x);
double tan(double x);
float tanf(float x);
double acos(double x);
float acosf(float x);
double asin(double x);
float asinf(float x);
double atan(double x);
float atanf(float x);
double sinh(double x);
float sinhf(float x);
double cosh(double x);
float coshf(float x);
double tanh(double x);
float tanhf(float x);
double asinh(double x);
float asinhf(float x);
double acosh(double x);
float acoshf(float x);
double atanh(double x);
float atanhf(float x);
double atan2(double y, double x);
float atan2f(float y, float x);
double exp(double x);
float expf(float x);
double exp2(double x);
float exp2f(float x);
double pow(double x, double y);
float powf(float x, float y);
double log(double x);
float logf(float x);
double log2(double x);
float log2f(float x);
double log10(double x);
float log10f(float x);
double fmod(double x, double y);
float fmodf(float x, float y);
/* remainder() was missing from this list although libm has always provided it -
 * nm libm.a shows `T remainder` and `T remainderf`, and openlibm_math.h declares
 * both.  Callers that included <math.h> or <cmath> therefore got an implicit
 * declaration in C and a hard `'remainder' was not declared in this scope' in
 * C++, with no way to reach the symbol short of including <openlibm_math.h>,
 * which nothing outside the libc build itself does.  It belongs next to fmod:
 * both are the two-argument residue functions and differ only in rounding the
 * quotient to nearest rather than toward zero. */
double remainder(double x, double y);
float remainderf(float x, float y);
double modf(double x, double *iptr);
float modff(float x, float *iptr);
double fmin(double x, double y);
float fminf(float x, float y);
double fmax(double x, double y);
float fmaxf(float x, float y);
double ldexp(double x, int exp);
float ldexpf(float x, int exp);
double frexp(double x, int *exp);
float frexpf(float x, int *exp);
double hypot(double x, double y);
float hypotf(float x, float y);
double ceil(double x);
float ceilf(float x);
double floor(double x);
float floorf(float x);
double cbrt(double x);
float cbrtf(float x);
double copysign(double x, double y);
float copysignf(float x, float y);
double rint(double x);
float rintf(float x);
long lrint(double x);
long lrintf(float x);
long long llrint(double x);
long long llrintf(float x);
double trunc(double x);
float truncf(float x);
double round(double x);
float roundf(float x);
long lround(double x);
long lroundf(float x);
long long llround(double x);
long long llroundf(float x);
double nearbyint(double x);
float nearbyintf(float x);
double scalbn(double x, int exp);
float scalbnf(float x, int exp);
/* C99 error/gamma and residue functions.  The symbols have always been in
 * openlibm (nm libopenlibm.a) but were never declared here, so callers got
 * implicit int-returning declarations - silently wrong for double results.
 * tgamma is the one exception: openlibm lacks it, so libgloss/compat.c
 * provides a Lanczos implementation (added for the CPython math/cmath
 * modules). */
double expm1(double x);
float expm1f(float x);
double log1p(double x);
float log1pf(float x);
double erf(double x);
float erff(float x);
double erfc(double x);
float erfcf(float x);
double lgamma(double x);
float lgammaf(float x);
double tgamma(double x);
float tgammaf(float x);
double nextafter(double x, double y);
float nextafterf(float x, float y);
double remquo(double x, double y, int *quo);
float remquof(float x, float y, int *quo);

#ifdef __cplusplus
}
#endif

#endif

#endif
