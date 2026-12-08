#ifndef ARCH_CONTEXT_H
#define ARCH_CONTEXT_H

#define RV64_INTEGER_FRAME_SIZE (38 * 8)
#ifdef RV64_USER_VECTOR
/* Optional single-hart board support. Do not expose V for a wider VLEN
 * than the configured frame can hold. The generic trap frame is unchanged. */
#define RV64_MAX_VLENB 32
#define RV64_FP_OFFSET RV64_INTEGER_FRAME_SIZE
#define RV64_FCSR_OFFSET (RV64_FP_OFFSET + 32 * 8)
#define RV64_VCSR_OFFSET (RV64_FCSR_OFFSET + 8)
#define RV64_VSTART_OFFSET (RV64_VCSR_OFFSET + 8)
#define RV64_VL_OFFSET (RV64_VSTART_OFFSET + 8)
#define RV64_VTYPE_OFFSET (RV64_VL_OFFSET + 8)
#define RV64_VECTOR_OFFSET (RV64_VTYPE_OFFSET + 16)
#define RV64_TRAP_FRAME_SIZE (RV64_VECTOR_OFFSET + 32 * RV64_MAX_VLENB)
#else
#define RV64_TRAP_FRAME_SIZE RV64_INTEGER_FRAME_SIZE
#endif

#ifndef __ASSEMBLER__
#include <stdint.h>
#include <stdbool.h>
#include <ewokos_config.h>

typedef struct {
  unsigned long pc;
  union {
    unsigned long ra;
    unsigned long lr;
  };
  unsigned long sp;
  unsigned long gp;
  unsigned long tp;
  unsigned long t0;
  unsigned long t1;
  unsigned long t2;
  unsigned long s0;
  unsigned long s1;
  unsigned  long gpr[8];
  unsigned long s2;
  unsigned long s3;
  unsigned long s4;
  unsigned long s5;
  unsigned long s6;
  unsigned long s7;
  unsigned long s8;
  unsigned long s9;
  unsigned long s10;
  unsigned long s11;
  unsigned long t3;
  unsigned long t4;
  unsigned long t5;
  unsigned long t6;
  /* Supervisor CSRs */
  unsigned long sstatus;
  unsigned long sbadaddr;
  unsigned long scause;
  /*saved a0*/
  unsigned long a0;

  unsigned long user_sp;
  unsigned long kernel_sp;
#ifdef RV64_USER_VECTOR
  unsigned long fp[32], fcsr, vcsr, vstart, vl, vtype, padding;
  unsigned char vectors[32 * RV64_MAX_VLENB];
#endif
} context_t;

#ifdef RV64_USER_VECTOR
extern unsigned long riscv_user_vlenb;
unsigned long riscv_probe_user_vector(void);
#define RISCV_USER_INITIAL_STATUS (0x46020 | (riscv_user_vlenb ? 0x200 : 0))
#else
#define RISCV_USER_INITIAL_STATUS 0x46020
#endif

#define CONTEXT_INIT(x) do{x.sstatus = RISCV_USER_INITIAL_STATUS; \
                           x.sp-=sizeof(context_t); \
                        }while(0)
#endif
#endif
