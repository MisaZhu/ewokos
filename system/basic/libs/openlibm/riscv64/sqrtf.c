/* riscv64 硬件平方根:软件 __ieee754_sqrtf 位操作实现在 riscv -O2 下
   对小输入(如 0.00038)返回 NaN(致 rmsnorm inv=NaN)。RISC-V 有 fsqrt.s/d
   硬件指令,直接用 __builtin 覆盖,精确且全输入域正确。 */
#include <openlibm_math.h>

OLM_DLLEXPORT float __ieee754_sqrtf(float x) { return __builtin_sqrtf(x); }
OLM_DLLEXPORT float sqrtf(float x) { return __builtin_sqrtf(x); }
OLM_DLLEXPORT double __ieee754_sqrt(double x) { return __builtin_sqrt(x); }
OLM_DLLEXPORT double sqrt(double x) { return __builtin_sqrt(x); }