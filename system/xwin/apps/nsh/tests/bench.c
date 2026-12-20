/* Appended to a private main.c copy by bench.py. No production command-line
 * switch or test event source is installed. Measure our own window only. */
#include <ewoksys/kernel_tic.h>
#include <ewoksys/proc.h>
#include <sys/wait.h>

const char *bench_mode;
unsigned bench_calls[4], bench_frames;
extern int bench_read(const char *,int *,int);
enum { B_BX, B_BY, B_STATE, B_X0, B_Y0, B_WIDTH, B_HEIGHT, B_FIRST, B_LAST, B_FIELDS };
enum { B_CREATED, B_REUSED, B_PAINTED, B_EVENTS, B_BATCH, B_FULL, B_PARTIAL, B_SKIPPED,
       B_SUBMITTED, B_RETAINED, B_PIXELS, B_DAMAGE, B_STATS };
static int repeats;
static uint64_t started_us;
static unsigned heap_peak, cpu_samples;
static uint64_t cpu_sum;
static bool success;

static uint64_t bench_time(void) {
    uint64_t ns=0;
    kernel_tic_nsec(&ns);
    return ns/1000;
}

static void sample_usage(void) {
    procinfo_t p;
    if(!proc_info(getpid(),&p)) {
        if(p.heap_size>heap_peak) heap_peak=p.heap_size;
        /* EwokOS exports a rolling window, not cumulative CPU ticks. */
        cpu_sum+=p.run_usec;
        ++cpu_samples;
    }
}

/* Wait for libx's queued handoff and xserverd's UPDATE consumption. This
 * measures the compositor acknowledgement, not a physical panel refresh. */
static bool consumed(xwin_t *w) {
    uint64_t until=bench_time()+3000000;
    while(w->xinfo && (w->present_pending || w->xinfo->update_requested)) {
        if(bench_time()>until)return false;
        if(w->present_pending)xwin_retry_pending_presents();
        usleep(200);
    }
    return w->xinfo && w->xinfo->visible && (!w->xinfo->fps_async || w->xinfo->front_index==1);
}

static bool region_hash(xwin_t *win,const int *s,unsigned *result) {
    grect_t r=win->xinfo->wsr;
    bool async=win->xinfo->fps_async;
    const uint32_t *data=async?win->ws_g2_shm:win->ws_g_shm;
    if(!data || (async ? win->ws_g2_shm_id!=win->xinfo->ws_g2_shm_id :
                          win->ws_g_shm_id!=win->xinfo->ws_g_shm_id) ||
       s[B_WIDTH]<1 || s[B_HEIGHT]<1 || s[B_X0]<0 || s[B_Y0]<0 ||
       s[B_WIDTH]>r.w-s[B_X0] || s[B_HEIGHT]>r.h-s[B_Y0])return false;
    uint32_t hash=2166136261u;
    for(int y=s[B_Y0];y<s[B_Y0]+s[B_HEIGHT];y+=2)
        for(int x=s[B_X0];x<s[B_X0]+s[B_WIDTH];x+=2)
            hash=(hash^data[y*r.w+x])*16777619u;
    *result=hash;
    return true;
}

static void click_self(xwin_t *w,int *s) {
    xevent_t event={.type=XEVT_MOUSE,.state=MOUSE_STATE_CLICK,.win=w->xinfo_shm_id};
    event.value.mouse.x=w->xinfo->wsr.x+s[B_BX];
    event.value.mouse.y=w->xinfo->wsr.y+s[B_BY];
    event.value.mouse.button=MOUSE_BUTTON_LEFT;
    xwin_dispatch_event(w->x,&event);
}

static void distribution(const char *what,unsigned *a) {
    for(int i=1;i<repeats;i++) {
        unsigned v=a[i];
        int j=i;
        while(j && a[j-1]>v){a[j]=a[j-1];--j;}
        a[j]=v;
    }
    printf("BENCH_LAT mode=%s stage=%s median_us=%u p95_us=%u max_us=%u\n",bench_mode,what,
           (a[(repeats-1)/2]+a[repeats/2])/2,a[(95*repeats+99)/100-1],a[repeats-1]);
}

static int measure(xwin_t *w,int *state,unsigned launch) {
    int start[B_STATS], end[B_STATS], values[2]={0,0};
    unsigned submit[200], ack[200], hashes[2]={0,0}, previous=0;
    /* Pause the real process snapshot before the two deterministic warmups.
     * PID defaults to descending on a new sort, then alternates. */
    if(!gallery) {
        click_self(w,state);
        if(!consumed(w) || bench_read("benchState",state,B_FIELDS)!=1 || state[B_STATE]==2)
            return 1;
    }
    unsigned calls[4],frames=0;
    uint64_t begin=0;
    for(int i=-2;i<repeats;i++) {
        if(!i) {
            if(bench_read("benchStats",start,B_STATS)!=1)return 2;
            memcpy(calls,bench_calls,sizeof calls);
            frames=bench_frames;
            cpu_samples=0;
            cpu_sum=0;
            begin=bench_time();
        }
        unsigned before=bench_frames;
        uint64_t t=bench_time();
        click_self(w,state);
        uint64_t sent=bench_time();
        if(before==bench_frames || nsh_failed() || !consumed(w))return 3;
        uint64_t finish=bench_time();
        if(i>=0){submit[i]=sent-t;ack[i]=finish-t;}
        int expected=gallery ? (i+2)%2 : 1-(i+2)%2;
        if(bench_read("benchState",state,B_FIELDS)!=1 || state[B_STATE]!=expected) {
            printf("BENCH_STATE i=%d expected=%d got=%d first=%d last=%d\n",
                   i,expected,state[B_STATE],state[B_FIRST],state[B_LAST]);
            return 4;
        }
        unsigned hash;
        if(!region_hash(w,state,&hash) || (i!=-2 && hash==previous))return 5;
        if(i<0) {
            hashes[expected]=hash;
            values[expected]=state[B_FIRST];
        } else if(hash!=hashes[expected] || state[B_FIRST]!=values[expected])return 6;
        previous=hash;
        sample_usage();
    }
    unsigned elapsed=bench_time()-begin;
    if(!elapsed || !cpu_samples || bench_read("benchStats",end,B_STATS)!=1)return 7;
    for(int j=0;j<B_STATS;j++)end[j]-=start[j];
    for(int j=0;j<4;j++)calls[j]=bench_calls[j]-calls[j];
    printf("BENCH_NATIVE mode=%s frames=%u layout_calls=%u draw_calls=%u signal_calls=%u widget_calls=%u created=%d reused=%d painted=%d events=%d batch=%d full=%d partial=%d skipped=%d submitted=%d retained=%d dirty_px=%u damage=%d\n",
           bench_mode,bench_frames-frames,calls[0],calls[1],calls[2],calls[3],end[B_CREATED],end[B_REUSED],end[B_PAINTED],
           end[B_EVENTS],end[B_BATCH],end[B_FULL],end[B_PARTIAL],end[B_SKIPPED],end[B_SUBMITTED],end[B_RETAINED],
           (unsigned)end[B_PIXELS],end[B_DAMAGE]);
    if(!strcmp(bench_mode,"legacy") ? end[B_EVENTS] || end[B_PAINTED] :
        end[B_EVENTS]!=repeats || end[B_PAINTED]<repeats)return 8;
    if(!strcmp(bench_mode,"batch") ? end[B_BATCH]<repeats : end[B_BATCH]!=0)return 9;
    distribution("dispatch_return",submit);
    distribution("consumed",ack);
    printf("BENCH_OK app=%s mode=%s n=%d launch_us=%u elapsed_us=%u fps_x100=%u window_cpu_x100=%u heap_peak_bytes=%u async=%d first=%d,%d pixels=%x,%x\n",
           gallery?"switch":"xprocs",bench_mode,repeats,launch,elapsed,
           (unsigned)(100000000ULL*repeats/elapsed),(unsigned)(cpu_sum/cpu_samples/100),
           heap_peak,w->xinfo->fps_async,values[0],values[1],hashes[0],hashes[1]);
    return 0;
}

void bench_loop(xwin_t *w) {
    int state[B_FIELDS];
    sample_usage();
    if(!w->xinfo || nsh_failed())return;
    if(bench_frames && bench_read("benchState",state,B_FIELDS)==1 && consumed(w)) {
        int error=measure(w,state,bench_time()-started_us);
        if(error)printf("BENCH_FAIL mode=%s stage=%d\n",bench_mode,error);
        success=!error;
    } else if(bench_time()-started_us<30000000) {
        usleep(1000);
        return;
    } else printf("BENCH_FAIL mode=%s startup frames=%u\n",bench_mode,bench_frames);
    xwin_close(w);
}

static int run_mode(char *app,const char *mode) {
    bench_mode=mode;
    char *args[]={"nshbench",!strcmp(app,"switch")?"--gallery":NSH_XPROCS_ENTRY,"Switch",NULL};
    return app_main(!strcmp(app,"switch")?3:2,args) || !success;
}

int main(int argc,char **argv) {
    started_us=bench_time();
    const char *modes[]={"legacy","full","batch"};
    if(argc==4 && (!strcmp(argv[1],"switch") || !strcmp(argv[1],"xprocs")) &&
       (repeats=atoi(argv[3]))>=2 && repeats<=200) {
        if(!strcmp(argv[2],"all") || !strcmp(argv[2],"reverse")) {
            int failed_mode=0;
            for(int i=0;i<3;i++) {
                int pid=fork(), status=0;
                if(pid<0)return 1;
                if(!pid) {
                    started_us=bench_time();
                    int ret=run_mode(argv[1],modes[!strcmp(argv[2],"all")?i:2-i]);
                    fflush(stdout);
                    _exit(ret);
                }
                if(waitpid(pid,&status,0)!=pid || WEXITSTATUS(status))failed_mode=1;
            }
            printf("BENCH_DONE app=%s result=%d\n",argv[1],failed_mode);
            return failed_mode;
        }
        for(int i=0;i<3;i++)if(!strcmp(argv[2],modes[i]))return run_mode(argv[1],modes[i]);
    }
    puts("nshbench xprocs|switch legacy|full|batch|all|reverse iterations(2..200)");
    return 2;
}
