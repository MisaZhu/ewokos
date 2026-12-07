#include <kevent.h>
#include <procinfo.h>
#include <sysinfo.h>

_Static_assert(sizeof(ewokos_addr_t) == 8, "RV64 addresses must be 64 bits");
_Static_assert(sizeof(ewokos_addr_t) == sizeof(void *), "address and pointer sizes must match");
_Static_assert(EWOK_STACK_ALIGN == 16, "the RV64 stack must be 16-byte aligned");
_Static_assert(EWOK_STACK_INIT_BIAS == 0, "RV64 entry must preserve stack alignment");
