#include <kernel/kernel.h>
#include <mm/kmalloc.h>
#include <mm/mmudef.h>
#include <kernel/core.h>
#include <stddef.h>
#include <sconf.h>
#include <kstring.h>
#include <atoi.h>
#include <kprintf.h>

kernel_conf_t _kernel_config;

/* Parse a size string like "512M" / "2G" (K/M/G suffix, case-insensitive;
   a bare number means bytes) into a 64-bit byte count. Returns 0 when the
   string is malformed, so callers fall back to their default. */
static ewokos_addr_t mem_size_atou(const char* s) {
    ewokos_addr_t v = 0;
    uint32_t i;
    for(i = 0; s[i] >= '0' && s[i] <= '9'; i++)
        v = v * 10 + (s[i] - '0');
    if(i == 0)
        return 0;

    ewokos_addr_t unit = 1;
    char c = s[i];
    if(c == 'K' || c == 'k')
        unit = (ewokos_addr_t)1 * KB;
    else if(c == 'M' || c == 'm')
        unit = (ewokos_addr_t)1 * MB;
    else if(c == 'G' || c == 'g')
        unit = (ewokos_addr_t)1 * GB;
    else if(c != 0)
        return 0;
    return v * unit;
}

static void load_kernel_config_file() {
    sconf_t* sconf = sconf_load("/etc/kernel/kernel.conf");
    if(sconf == NULL)
        return;

    const char* v = sconf_get(sconf, "machine");
    if(v[0] != 0)
        sstrncpy(_sys_info.machine, v, MACHINE_MAX-1);

    v = sconf_get(sconf, "cores");
    if(v[0] != 0)
        _kernel_config.cores = atoi(v);

    v = sconf_get(sconf, "timer_freq");
    if(v[0] != 0)
        _kernel_config.timer_freq = atoi(v);

    v = sconf_get(sconf, "max_proc_num");
    if(v[0] != 0)
        _kernel_config.max_proc_num = atoi(v);
    

    v = sconf_get(sconf, "max_task_num");
    if(v[0] != 0)
        _kernel_config.max_task_num = atoi(v);

    v = sconf_get(sconf, "max_task_per_proc");
    if(v[0] != 0)
        _kernel_config.max_task_per_proc = atoi(v);

    v = sconf_get(sconf, "uart_baud");
    if(v[0] != 0)
        _kernel_config.uart_baud = atoi(v);

    v = sconf_get(sconf, "contig_phy_range");
    if(v[0] != 0)
        _kernel_config.contig_phy_range = mem_size_atou(v);

    sconf_free(sconf);
}

void load_kernel_config(void) {
    memset(&_kernel_config, 0, sizeof(kernel_conf_t));
    load_kernel_config_file();

    uint32_t cores_max = get_cpu_cores();
    if(_kernel_config.cores == 0 || _kernel_config.cores > cores_max)
        _kernel_config.cores = cores_max;

    if(_kernel_config.timer_freq < 256)
        _kernel_config.timer_freq = 256;

    if(_kernel_config.max_proc_num > MAX_PROC_NUM)
        _kernel_config.max_proc_num = MAX_PROC_NUM;

    if(_kernel_config.max_proc_num < MAX_PROC_NUM_DEF)
        _kernel_config.max_proc_num = MAX_PROC_NUM_DEF;

    if(_kernel_config.max_task_num < _kernel_config.max_proc_num*4)
        _kernel_config.max_task_num = _kernel_config.max_proc_num*4;

    /* pids are indexes into vsyscall_info_t.proc_info[MAX_PROC_NUM]; tasks
       past that limit are invisible to libc proc_getpid()/proc_get_uuid(),
       which makes vfsd treat fresh fork children as already dead and drop
       their fd tables (sshd then cannot dup() its socket). */
    if(_kernel_config.max_task_num > MAX_PROC_NUM)
        _kernel_config.max_task_num = MAX_PROC_NUM;
    if(_kernel_config.max_proc_num > _kernel_config.max_task_num)
        _kernel_config.max_proc_num = _kernel_config.max_task_num;

    if(_kernel_config.max_task_per_proc < MAX_TASK_PER_PROC_DEF)
        _kernel_config.max_task_per_proc = MAX_TASK_PER_PROC_DEF;

    if(_kernel_config.uart_baud == 0)
        _kernel_config.uart_baud = 115200;
}
