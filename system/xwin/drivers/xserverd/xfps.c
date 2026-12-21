#include "xfps.h"
#include <ewoksys/kernel_tic.h>
#include <ewoksys/mstr.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint64_t x_now_us(void) {
    uint64_t ns;
    return kernel_tic_nsec(&ns)==0 ? ns/1000 : kernel_tic_ms(0)*1000;
}

/* The primary display's last 256 non-cursor, non-blank submits. Only the
 * compositor writes here. Readers copy the ring under a private lock and
 * release it before formatting, with no outbound IPC or X lock. */
#define SAMPLES 256
typedef struct {
    unsigned kind, step, animation;
    uint64_t end;
    unsigned gap, draw, submit;
} sample_t;

static struct {
    sample_t ring[SAMPLES];
    unsigned count, failed;
} logbook;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

void x_fps_commit(unsigned kind, unsigned step, unsigned animation, uint64_t start,
                  uint64_t submit, uint64_t end, int result) {
    if(kind==FPS_NONE || kind>=FPS_COUNT || end<submit || submit<start) return;
    pthread_mutex_lock(&lock);
    if(result!=0) logbook.failed++;
    else {
        unsigned n=logbook.count;
        sample_t* last=&logbook.ring[(n-1)%SAMPLES];
        /* An animation is one continuous run, even if the server missed
         * steps. Event-driven repaints must be consecutive to form a gap. */
        unsigned gap=0;
        if(n && last->kind==kind && last->animation==animation &&
                (animation || kind==FPS_GLASS || kind==FPS_MOVE || step==last->step+1) && end>last->end)
            gap=(unsigned)(end-last->end);
        logbook.ring[n%SAMPLES]=(sample_t){kind,step,animation,end,gap,
                (unsigned)(submit-start),(unsigned)(end-submit)};
        logbook.count=n+1;
    }
    pthread_mutex_unlock(&lock);
}

char* x_fps_report(const char* detail) {
    static const char* const names[FPS_COUNT]={"", "compose","glass","overview","zoom","minimize","slide","move"};
    unsigned selected=0;
    if(detail) {
        while(selected<FPS_COUNT && strcmp(names[selected],detail)) selected++;
        if(!selected || selected==FPS_COUNT)
            return str_detach(str_new("fps [compose|glass|overview|zoom|minimize|slide|move]\n"));
    }
    sample_t* copy=malloc(sizeof logbook.ring);
    if(!copy) return str_detach(str_new("out of memory\n"));
    pthread_mutex_lock(&lock);
    unsigned end=logbook.count, failed=logbook.failed;
    memcpy(copy,logbook.ring,sizeof logbook.ring);
    pthread_mutex_unlock(&lock);
    unsigned first=end>SAMPLES ? end-SAMPLES : 0;
    char line[200];
    snprintf(line,sizeof line,"disp0 flush_ok=%u failed=%u window=%u target_us=16667 late>18000 missed=round(gap/period)-1\n",
            end,failed,end-first);
    str_t* out=str_new(line);
    for(unsigned k=1;k<FPS_COUNT;k++) {
        if(selected && k!=selected) continue;
        unsigned count=0,gaps=0,late=0,missed=0,max=0;
        uint64_t total=0,draw=0,submit=0;
        for(unsigned i=first;i<end;i++) {
            sample_t* s=&copy[i%SAMPLES];
            if(s->kind!=k) continue;
            count++; draw+=s->draw; submit+=s->submit;
            if(s->gap && i!=first) {
                gaps++; total+=s->gap;
                if(s->gap>max) max=s->gap;
                if(s->gap>18000) late++;
                unsigned slots=((uint64_t)s->gap*60+500000)/1000000;
                if(slots>1) missed+=slots-1;
            }
        }
        snprintf(line,sizeof line,"%s count=%u gaps=%u mean_us=%u max_us=%u late=%u missed=%u draw_us=%u submit_us=%u\n",
            names[k],count,gaps,gaps?(unsigned)(total/gaps):0,max,late,missed,
            count?(unsigned)(draw/count):0,count?(unsigned)(submit/count):0);
        str_add(out,line);
    }
    if(selected) {
        str_add(out,"seq run end_us gap_us draw_us submit_us\n");
        for(unsigned i=first;i<end;i++) {
            sample_t* s=&copy[i%SAMPLES];
            if(s->kind!=selected) continue;
            snprintf(line,sizeof line,"%u %u %u%06u %u %u %u\n",i+1,s->animation,
                    (unsigned)(s->end/1000000),(unsigned)(s->end%1000000),s->gap,s->draw,s->submit);
            str_add(out,line);
        }
    }
    free(copy);
    return str_detach(out);
}

/* Inclusive times, under the X lock. Timings for child calls are included
 * in their parent. Diagnostics never submit work to the window manager. */
static struct { unsigned count,max; uint64_t total; } phases[PH_COUNT];

void x_phase(unsigned phase, uint64_t start) {
    uint64_t end=x_now_us();
    unsigned elapsed=end>start ? (unsigned)(end-start) : 0;
    phases[phase].count++;
    phases[phase].total+=elapsed;
    if(elapsed>phases[phase].max) phases[phase].max=elapsed;
}

char* x_phase_report(void) {
    static const char* const names[PH_COUNT]={"poll","full","desktop","xwm","backdrop",
        "frost","mask","client","blend","animation","info","repaint","snapshot","rebuild","release","prepoll"};
    str_t* out=str_new("inclusive phase totals (nested; do not add)\n");
    for(unsigned i=0;i<PH_COUNT;i++) {
        char line[112];
        uint64_t t=phases[i].total;
        unsigned n=phases[i].count;
        snprintf(line,sizeof line,"%s n=%u us=%u%06u avg=%u max=%u\n",names[i],n,
                (unsigned)(t/1000000),(unsigned)(t%1000000),n?(unsigned)(t/n):0,phases[i].max);
        str_add(out,line);
    }
    return str_detach(out);
}
