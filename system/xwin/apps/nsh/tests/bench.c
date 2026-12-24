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
       B_SUBMITTED, B_RETAINED, B_PIXELS, B_DAMAGE,
       B_CMD_FRAMES, B_CMD_ROWS, B_CMD_FIELDS, B_CMD_BYTES, B_CMD_REFS,
       B_SCRATCH_GROWS, B_SLOT_GROWS, B_SCRATCH_BYTES, B_DIRECT, B_DIRECT_ROWS,
       B_SNAPSHOTS, B_HAS_DIRECT, B_STATS };
static int repeats;
static uint64_t started_us;
static unsigned heap_peak, cpu_samples;
static uint64_t cpu_sum;
static unsigned cpu_misses, ack_polls, ack_calls;
static unsigned motion_seconds=8;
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
    } else ++cpu_misses;
}

/* Wait for libx's queued handoff and xserverd's UPDATE consumption. This
 * measures the compositor acknowledgement, not a physical panel refresh. */
static bool consumed(xwin_t *w) {
    ++ack_calls;
    uint64_t until=bench_time()+3000000;
    while(w->xinfo && (w->present_pending || w->xinfo->update_requested)) {
        if(bench_time()>until)return false;
        if(w->present_pending)xwin_retry_pending_presents();
        ++ack_polls;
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
    desktop_begin_frame(); /* synthetic single-event turn without x_run */
    xwin_dispatch_event(w->x,&event);
    desktop_submit();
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
    int capacity=end[B_SCRATCH_BYTES], has_direct=end[B_HAS_DIRECT];
    for(int j=0;j<B_STATS;j++)end[j]-=start[j];
    for(int j=0;j<4;j++)calls[j]=bench_calls[j]-calls[j];
    printf("BENCH_NATIVE mode=%s frames=%u layout_calls=%u draw_calls=%u signal_calls=%u widget_calls=%u created=%d reused=%d painted=%d events=%d batch=%d full=%d partial=%d skipped=%d submitted=%d retained=%d dirty_px=%u damage=%d\n",
           bench_mode,bench_frames-frames,calls[0],calls[1],calls[2],calls[3],end[B_CREATED],end[B_REUSED],end[B_PAINTED],
           end[B_EVENTS],end[B_BATCH],end[B_FULL],end[B_PARTIAL],end[B_SKIPPED],end[B_SUBMITTED],end[B_RETAINED],
           (unsigned)end[B_PIXELS],end[B_DAMAGE]);
    printf("BENCH_COMMANDS mode=%s frames=%d rows=%d fields=%d bytes=%d refs=%d\n",
           bench_mode,end[B_CMD_FRAMES],end[B_CMD_ROWS],end[B_CMD_FIELDS],end[B_CMD_BYTES],end[B_CMD_REFS]);
    if(has_direct) {
        printf("BENCH_DIRECT frames=%d rows=%d snapshots=%d scratchGrows=%d slotGrows=%d scratchBytes=%d\n",
               end[B_DIRECT],end[B_DIRECT_ROWS],end[B_SNAPSHOTS],end[B_SCRATCH_GROWS],end[B_SLOT_GROWS],capacity);
        if(!strcmp(bench_mode,"batch") && (end[B_DIRECT]!=end[B_BATCH] || end[B_DIRECT_ROWS]!=end[B_SUBMITTED] ||
           end[B_SNAPSHOTS] || end[B_CMD_FRAMES]!=end[B_DIRECT] || !capacity))return 10;
    }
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

static const char *demo;
int main(int argc,char **argv) {
    started_us=bench_time();
    if(argc>=2 && (!strcmp(argv[1],"Tailwind") || !strcmp(argv[1],"Animations") ||
                   !strcmp(argv[1],"Effects"))){
        int n=!strcmp(argv[1],"Effects")?3:2;
        if(argc==n+1){
            char *end=NULL;
            unsigned long t=strtoul(argv[n],&end,10);
            if(*end || !t || t>30)goto usage;
            motion_seconds=t;
            argv[--argc]=NULL;
        }
    }
    if(argc==3 && !strcmp(argv[1],"Effects")){
        bench_mode=demo=argv[1];
        return app_main(2,argv+1) || !success;
    }
    if(argc==2 && (!strcmp(argv[1],"Tailwind") || !strcmp(argv[1],"Animations"))){
        bench_mode=demo=argv[1];
        char *args[]={"nshbench","--gallery",argv[1],NULL};
        return app_main(3,args) || !success;
    }
    const char *modes[]={"legacy","full","batch"};
    if(argc==4 && (!strcmp(argv[1],"switch") || !strcmp(argv[1],"xprocs")) &&
       (repeats=atoi(argv[3]))>=2 && repeats<=200) {
        /* Keep the same process layout when running only the batch pair
         * in QEMU. The standalone "batch" command still runs in-process. */
        int batch_only=!strcmp(argv[2],"batch-only");
        if(batch_only || !strcmp(argv[2],"all") || !strcmp(argv[2],"reverse")) {
            int failed_mode=0;
            for(int i=batch_only?2:0;i<3;i++) {
                int pid=fork(), status=0;
                if(pid<0)return 1;
                if(!pid) {
                    started_us=bench_time();
                    int ret=run_mode(argv[1],modes[!strcmp(argv[2],"reverse")?2-i:i]);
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
usage:
    puts("nshbench Tailwind|Animations [seconds 1..30, default 8]");
    puts("nshbench Effects file.tsx [seconds 1..30, default 8]");
    puts("nshbench xprocs|switch legacy|full|batch|all|reverse|batch-only iterations(2..200)");
    return 2;
}

/* Only setup and scripted clicks poll for acknowledgement. During playback
 * sample the preceding frame at loop entry, before repaint. Coalesced or
 * still-pending updates never contribute guessed frames to the observed rate. */

enum { WHEEL_X=B_FIELDS,WHEEL_Y,M_FIELDS };
#include <ewoksys/vdevice.h>
// Device-wide display submissions. Other clients can contribute to this
// number. It is not a per-window scanout fence.
static bool display_pushes(unsigned *value) {
    char *s=dev_cmd("/dev/disp0","fps");
    if(!s)return false;
    const char *p=strstr(s,"frames=");
    bool found=p!=NULL;
    if(found)*value=strtoul(p+7,NULL,10);
    free(s);
    return found;
}

/* Inclusive timings. loop_pump includes tick and synchronous paint, but
 * excludes acknowledgement polling, probe hashing and deadline sleep. */
static bool timing_active;
enum { MAX_SAMPLES=4096 };
static unsigned stage_us[4][MAX_SAMPLES], stage_count[4];
static void bench_stage(int stage,uint64_t start) {
    if(timing_active && stage_count[stage]<MAX_SAMPLES)
        stage_us[stage][stage_count[stage]++]=bench_time()-start;
}

static void stage_results(void) {
    const char* names[]={"render","loop_pump","hash_sample","tick"};
    for(int i=0;i<4;i++){
        repeats=stage_count[i];
        if(!repeats)continue;
        uint64_t sum=0;
        for(int j=0;j<repeats;j++)sum+=stage_us[i][j];
        printf("MOTION_STAGE demo=%s stage=%s n=%d avg_us=%u\n",
               demo,names[i],repeats,(unsigned)(sum/repeats));
        distribution(names[i],stage_us[i]);
    }
}

static int motion_probe(xwin_t *w) {
    static unsigned before;
    static bool display_ok;
    static int s[M_FIELDS], clicks, wheels, phase, count, over;
    static unsigned seen, hash, lat[8], dispatch[8], ack[8], intervals[MAX_SAMPLES], renders;
    static unsigned click_polls, steady_polls, steady_calls;
    static int server;
    static unsigned server_samples;
    static uint64_t server_sum;
    static uint64_t start_ms;
    static uint64_t start,last,sampled;
    if(!bench_frames)return bench_time()-started_us>15000000?1:0;
    static unsigned not_ready,observed;
    if(!w->xinfo || nsh_failed() || (phase<3 && !consumed(w)))return 2;
    uint64_t now=bench_time();
    if(!phase && !strcmp(demo,"Effects")){
        s[B_BX]=240; s[B_BY]=510;
        click_self(w,s);
        s[B_X0]=24; s[B_Y0]=300; s[B_WIDTH]=432; s[B_HEIGHT]=130;
        phase=2; start=now;
        return 0;
    }
    if(phase<2){
        if(now-started_us>60000000)return 3;
        if(bench_read("motionState",s,M_FIELDS)!=1)return 4;
        int dir=s[phase?B_LAST:B_FIRST];
        if(dir){
            if(++wheels>120)return 5;
            xevent_t ev={.type=XEVT_MOUSE,.state=MOUSE_STATE_MOVE,.win=w->xinfo_shm_id};
            ev.value.mouse.x=w->xinfo->wsr.x+s[WHEEL_X];
            ev.value.mouse.y=w->xinfo->wsr.y+s[WHEEL_Y];
            ev.value.mouse.button=dir>0?MOUSE_BUTTON_SCROLL_DOWN:MOUSE_BUTTON_SCROLL_UP;
            desktop_begin_frame();
            xwin_dispatch_event(w->x,&ev);
            desktop_submit();
            return 0;
        }
        if(!phase){
            int want=!strcmp(demo,"Tailwind")?s[B_STATE]+1:1-s[B_STATE];
            unsigned polls=ack_polls;
            uint64_t t=bench_time();
            click_self(w,s);
            uint64_t handled=bench_time();
            if(!consumed(w))return 6;
            uint64_t done=bench_time();
            dispatch[clicks]=handled-t;
            ack[clicks]=done-handled;
            lat[clicks++]=done-t;
            click_polls+=ack_polls-polls;
            if(bench_read("motionState",s,M_FIELDS)!=1 || s[B_STATE]!=want){
                printf("MOTION_CLICK expected=%d got=%d x=%d y=%d\n",want,s[B_STATE],s[B_BX],s[B_BY]);
                return 7;
            }
            if(clicks==8){
                repeats=clicks;
                distribution("click_ack",lat);
                distribution("click_handler",dispatch);
                distribution("click_wait",ack);
                printf("MOTION_CLICK demo=%s clicks=%d polls=%u\n",demo,clicks,click_polls);
                phase=1;
            }
            return 0;
        }
        printf("MOTION_REGION demo=%s wheels=%d box=%d,%d,%d,%d\n",demo,wheels,s[B_X0],s[B_Y0],s[B_WIDTH],s[B_HEIGHT]);
        phase=2;
        start=now;
        return 0;
    }
    if(phase==2){
        // Discard a full two-second kernel run_usec accounting window.
        if(now-start<2100000)return 0;
        server=dev_get_pid("/dev/x");
        display_ok=display_pushes(&before);
        seen=renders=bench_frames;
        if(!region_hash(w,s,&hash))return 8;
        steady_polls=ack_polls;
        steady_calls=ack_calls;
        cpu_sum=cpu_samples=cpu_misses=0;
        start_ms=kernel_tic_ms(0);
        start=last=now=bench_time();
        phase=3;
        timing_active=true;
    }
    uint64_t now_ms=kernel_tic_ms(0);
    if(now-sampled>=100000){
        sample_usage();
        procinfo_t info;
        if(server>0 && !proc_info(server,&info)){
            server_sum+=info.run_usec;
            ++server_samples;
        }
        sampled=now;
    }
    if(!w->xinfo->visible)return 2;
    if(seen!=bench_frames && (w->present_pending ||
           __atomic_load_n(&w->xinfo->update_requested,__ATOMIC_ACQUIRE) ||
           (w->xinfo->fps_async && w->xinfo->front_index!=1))){
        ++not_ready;
    } else if(seen!=bench_frames){
        unsigned curr;
        uint64_t hash_start=bench_time();
        if(!region_hash(w,s,&curr))return 9;
        bench_stage(2,hash_start);
        seen=bench_frames;
        ++observed;
        if(curr!=hash){
            hash=curr;
            if(count<MAX_SAMPLES)intervals[count]=now-last;
            ++count;
            if(now-last>20000)over++;
            last=now;
        }
    }
    unsigned elapsed=now-start;
    if(elapsed<motion_seconds*1000000u)return 0;
    timing_active=false;
    unsigned after;
    if(display_ok && display_pushes(&after))
        printf("MOTION_DISPLAY demo=%s pushes=%u fps_x100=%u\n",demo,after-before,
               (unsigned)(100000000ULL*(after-before)/elapsed));
    printf("MOTION_WINDOW demo=%s start_ms=%llu end_ms=%llu seconds=%u poll_calls=%u polls=%u cpu_misses=%u\n",
           demo,(unsigned long long)start_ms,(unsigned long long)now_ms,motion_seconds,
           ack_calls-steady_calls,ack_polls-steady_polls,cpu_misses);
    printf("MOTION_SERVER demo=%s pid=%d cpu_x100=%d samples=%u\n",demo,server,
           server_samples?(int)(server_sum/server_samples/100):-1,server_samples);
    if(ack_calls!=steady_calls || ack_polls!=steady_polls)return 12;
    if(!cpu_samples)return 10;
    if(count){
        repeats=count<MAX_SAMPLES?count:MAX_SAMPLES;
        distribution("changed_interval",intervals);
    }
    printf("MOTION_OBS demo=%s async=%d not_ready=%u observed=%u unobserved=%u unchanged=%u\n",
           demo,w->xinfo->fps_async,not_ready,observed,bench_frames-renders-observed,observed-count);
    stage_results();
    printf("MOTION_RESULT demo=%s elapsed_us=%u renders=%u changed=%d fps_x100=%u over20ms=%d tail_us=%u cpu_x100=%u samples=%u\n",
           demo,elapsed,bench_frames-renders,count,(unsigned)(100000000ULL*count/elapsed),over,
           (unsigned)(now-last),(unsigned)(cpu_sum/cpu_samples/100),cpu_samples);
    if(!observed && not_ready && w->xinfo->fps_async && bench_frames>renders){
        printf("MOTION_INCONCLUSIVE demo=%s reason=async_pending\n",demo);
        return -2;
    }
    return count>1?-1:11;
}

extern void widget_gpu_stats(unsigned *) __attribute__((weak));
int bench_probe(xwin_t *w,int entering){
    // The setup probe runs after pumping. The timed probe exclusively runs
    // before pumping so pending frames are retried only by production libx.
    if(entering!=(int)timing_active)return 0;
    if(!demo){bench_loop(w);return 1;}
    int rc=motion_probe(w);
    if(!rc)return 0;
    if(widget_gpu_stats){
        unsigned v[7]={0};
        widget_gpu_stats(v);
        printf("MOTION_GPU demo=%s success=%u gradient=%u shadow=%u transform=%u animation=%u fallback=%u error=%u\n",
               demo,v[0],v[1],v[2],v[3],v[4],v[5],v[6]);
    }
    success=rc<0;
    if(!success)printf("MOTION_FAIL demo=%s stage=%d\n",demo,rc);
    xwin_close(w);
    return 1;
}
