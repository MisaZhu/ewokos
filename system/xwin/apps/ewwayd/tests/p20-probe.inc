/* Disposable QEMU compositor only. No probes or test keys in release builds. */
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <signal.h>
#include "wm.h"

static procinfo_t processes[256];
static int desktop_process(procinfo_t *p) {
    return p->type==TASK_TYPE_PROC && p->uid==(int)getuid() &&
        p->state!=UNUSED && p->state!=ZOMBIE &&
        (p->pid==getpid() || !strncmp(p->cmd,"ewwayd services ",16) ||
         !strncmp(p->cmd,"/apps/nsh/wlnsh ",16));
}

static void sample_desktop(int mode) {
    int n=syscall2(SYS_GET_PROCS,256,(ewokos_addr_t)processes);
    if(n<1 || n>=256) { klog("P20_PROBE_FAIL\n"); return; }
    unsigned cpu=0,heap=0,shm=0,apps=0;
    for(int i=0;i<n;i++) {
        procinfo_t *p=&processes[i];
        if(!desktop_process(p)) continue;
        if(mode==1 && p->father_pid==getpid() &&
           !strncmp(p->cmd,"/apps/nsh/wlnsh --resident ",27) &&
           p->uuid && proc_check_uuid(p->pid,p->uuid)) {
            klog("P20_CRASH t=%llu\n",kernel_tic_ms(0));
            kill(p->pid,SIGKILL);
        }
        if(mode==2) {
            const char *role=p->pid==getpid() ? "ewwayd":
                !strncmp(p->cmd,"ewwayd services ",16) ? "services":
                strstr(p->cmd," --resident ") ? "resident":
                strstr(p->cmd,"notes") ? "notes":strstr(p->cmd,"calc") ? "calc":"nsh";
            klog("P20_PROC role=%s pid=%d uuid=%u heap=%u shm=%u\n",
                role,p->pid,p->uuid,p->heap_size,p->shm_size);
        }
        apps++;
        heap+=p->heap_size;
        shm+=p->shm_size;
        cpu+=p->run_usec;
        for(int j=0;j<n;j++) if(processes[j].type==TASK_TYPE_THREAD &&
            processes[j].father_pid==p->pid) cpu+=processes[j].run_usec;
    }
    klog("P20_SAMPLE t=%llu count=%u cpu=%u heap=%u shm=%u\n",
        kernel_tic_ms(0),apps,cpu,heap,shm);
}

static uint64_t last_sample;
static void p20_poll(void) {
    uint64_t now=kernel_tic_ms(0);
    if(now>=last_sample+500) {
        last_sample=now;
        sample_desktop(0);
    }
}

uint64_t p20_input;
unsigned p20_code;
void p20_mark(unsigned code) {
    if(code==67) sample_desktop(1);
    else if(code==68) sample_desktop(2);
    else {
        p20_code=code;
        uint64_t ns;
        p20_input=kernel_tic_nsec(&ns) ? kernel_tic_ms(0)*1000:ns/1000;
    }
}
