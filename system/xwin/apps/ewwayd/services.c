/* Only the helper calls device RPCs. Compositor traffic is restricted to
 * a private page mapped by the parent and its worker before listen(). */
#include "services.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/shm.h>
#include <sys/wait.h>
#ifndef SERVICE_HOST_TEST
#include <ewoksys/devcmd.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/proc.h>
#include <ewoksys/proto.h>
#include <ewoksys/sys.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/klog.h>
#ifndef EWWAYD_LEGACY
#include <pthread.h>
#include "prefs.h"
#endif
#endif

enum { PREFS=1,VOLUME,BRIGHTNESS, SAMPLE_MS=2000, STALE_MS=7000 };
typedef struct { int op,percent; } command_t;
typedef struct {
    char clock[6],date[16],network[32];
    int battery,charging,volume,brightness,brightness_control;
    int failed;
} sample_t;
static service_state_t state={.battery=-1,.charging=-1,.volume=-1,.brightness=-1};
static int dirty;

const service_state_t *services_get(void) { return &state; }

void services_notify(const char *title,const char *body) {
    if(!title || !*title || !body) return;
    service_notice_t *n=state.notices;
    if(state.count<SERVICE_NOTICES) ++state.count;
    if(state.unread<state.count) ++state.unread;
    memmove(n+1,n,(state.count-1)*sizeof(*n));
    snprintf(n->time,sizeof(n->time),"%s",state.clock);
    snprintf(n->title,sizeof(n->title),"%s",title);
    snprintf(n->body,sizeof(n->body),"%s",body);
    dirty=1;
}

void services_read(void) {
    if(state.unread) dirty=1;
    state.unread=0;
}

void services_clear(void) {
    memset(state.notices,0,sizeof(state.notices));
    state.count=state.unread=0;
    dirty=1;
}

#ifndef EWWAYD_LEGACY
static const sample_t unavailable={.battery=-1,.charging=-1,.volume=-1,.brightness=-1};
#ifndef SERVICE_HOST_TEST
/* ready transfers exclusive ownership of sample, using acquire/release.
 * Independent control slots coalesce slider motion. Zero means no request. */
typedef struct {
    int ready,stop,request[4],spaces_ready;
    space_record_t spaces;
    sample_t sample;
} channel_t;
static channel_t *channel;
static space_record_t latest;
static int pending_spaces;

/* Only the compositor updates latest. While the worker owns the shared
 * slot, coalesce subsequent layout changes into a single new record. */
static void send_spaces(void) {
    if(!channel || !pending_spaces ||
       __atomic_load_n(&channel->spaces_ready,__ATOMIC_ACQUIRE)) return;
    channel->spaces=latest;
    pending_spaces=0;
    __atomic_store_n(&channel->spaces_ready,1,__ATOMIC_RELEASE);
}
static int received,worker_pid;
static uint64_t last_sample,next_reap;
#endif

static void publish(const sample_t *s) {
    if(memcmp(state.clock,s->clock,sizeof(s->clock)) ||
       memcmp(state.date,s->date,sizeof(s->date)) ||
       memcmp(state.network,s->network,sizeof(s->network)) ||
       state.battery!=s->battery || state.charging!=s->charging ||
       state.volume!=s->volume || state.brightness!=s->brightness ||
       state.brightness_control!=s->brightness_control) dirty=1;
    memcpy(state.clock,s->clock,sizeof(s->clock));
    memcpy(state.date,s->date,sizeof(s->date));
    if(s->battery>=0 && s->battery<=15 && !s->charging &&
       (state.battery<0 || state.battery>15 || state.charging))
        services_notify("Battery","Low battery");
    if(s->charging>=0 && state.charging>=0 && state.charging!=s->charging)
        services_notify("Power",s->charging ? "Charging":"Running on battery");
    if(state.network[0] && s->network[0] && strcmp(state.network,s->network))
        services_notify("Network",!strcmp(s->network,"Offline") ? "Address lost":"New network address");
    memcpy(state.network,s->network,sizeof(s->network));
    state.battery=s->battery;
    state.charging=s->charging;
    state.volume=s->volume;
    state.brightness=s->brightness;
    state.brightness_control=s->brightness_control;
    if(s->failed==PREFS) services_notify("Desktop","Could not save preferences");
    else if(s->failed)
        services_notify(s->failed==VOLUME ? "Volume":"Brightness","Could not confirm requested level");
}

#ifndef SERVICE_HOST_TEST
enum { SND_SET=0xf8,SND_GET=0xf9 };
static int sound(int level) {
    proto_t in,out;
    PF->init(&in);
    PF->init(&out);
    if(level>=0) PF->addi(&in,level);
    int result=-1;
    if(!dev_cntl("/dev/sound0",level>=0 ? SND_SET:SND_GET,&in,&out)) {
        int32_t size=0;
        void *data=proto_read(&out,&size);
        if(data && size==sizeof(result)) memcpy(&result,data,sizeof(result));
    }
    PF->clear(&in);
    PF->clear(&out);
    return result;
}

/* libc time() may return uptime or a cached estimate after a failed
 * query. Only a successful timed response is a current reading. */
static time_t wall_clock(void) {
    proto_t out;
    PF->init(&out);
    time_t now=0;
    if(!dev_cntl("/dev/time",0,NULL,&out) && !proto_read_int(&out))
        now=proto_read_int(&out);
    PF->clear(&out);
    return now;
}

static int power(uint8_t data[3]) {
    sys_info_t sys={0};
    /* virt's power driver intentionally simulates a ramp. */
    if(sys_get_sys_info(&sys)<0 || !strcmp(sys.machine,"virt")) return -1;
    int fd=open("/dev/power0",O_RDONLY|O_NONBLOCK);
    if(fd<0) return -1;
    int bytes=read(fd,data,3);
    close(fd);
    return bytes;
}
#endif

/* netd's "ip" response is a JSON array of flat string dictionaries.
 * Report the address, not an inferred Internet connectivity status. */
static const char *skip(const char *p) {
    return p+strspn(p," \t\r\n");
}

static int address(const char *p,size_t n) {
    const char *end=p+n;
    for(int i=0;i<4;i++) {
        unsigned v=0;
        const char *start=p;
        while(p<end && *p>='0' && *p<='9') {
            v=v*10+*p++-'0';
            if(v>255 || p-start>3) return 0;
        }
        if(p==start || (p-start>1 && *start=='0')) return 0;
        if(i<3 && (p==end || *p++!='.')) return 0;
    }
    return p==end;
}

static void network(char *out,const char *raw) {
    if(!raw || strlen(raw)>16384) return;
    const char *p=skip(raw);
    if(*p!='[') return;
    p=skip(p+1);
    char ip[16]="Offline";
    while(*p!=']') {
        if(*p!='{') return;
        p=skip(p+1);
        int found=0;
        for(;;) {
            if(*p!='"') return;
            const char *key=p+1,*end=strchr(key,'"');
            if(!end || *(p=skip(end+1))!=':') return;
            int match=end-key==2 && !memcmp(key,"ip",2);
            p=skip(p+1);
            if(*p!='"') return;
            const char *value=p+1;
            end=strchr(value,'"');
            if(!end) return;
            if(match) {
                size_t size=end-value;
                if(found || !address(value,size)) return;
                found=1;
                if(!strncmp(value,"127.",4) || !strncmp(value,"0.",2)) {
                    /* Loopback and an unassigned address do not count. */
                } else if(!strcmp(ip,"Offline")) {
                    memcpy(ip,value,size);
                    ip[size]=0;
                }
            }
            p=skip(end+1);
            if(*p!=',') break;
            p=skip(p+1);
        }
        if(!found || *p!='}') return;
        p=skip(p+1);
        if(*p==']') break;
        if(*p!=',') return;
        p=skip(p+1);
        if(*p==']') return;
    }
    if(!*skip(p+1)) strcpy(out,ip);
}

/* Backlight DCS uses 0..255. As on Misa, never black out the panel. */
static int level(const char *s) {
    if(!s || strncmp(s,"brightness=",11)) return -1;
    s+=11;
    if(!strcmp(s,"unset\n") || !strcmp(s,"unset")) return -2;
    unsigned n=0,value=0;
    while(*s>='0' && *s<='9') {
        if(++n>3) return -1;
        value=value*10+*s++-'0';
    }
    return n && value<=255 && !*skip(s) ? (int)value:-1;
}

static int panel(const char *cmd) {
    char *reply=dev_cmd("/dev/disp0",cmd);
    int result=level(reply);
    free(reply);
    return result;
}

static void read_controls(sample_t *s,command_t command) {
    s->failed=0;
    int target=-1,ack=0;
    if(command.op==VOLUME) ack=sound(command.percent);
    if(command.op==BRIGHTNESS) {
        target=(command.percent*255+50)/100;
        if(target<8) target=8;
        char cmd[24];
        snprintf(cmd,sizeof(cmd),"brightness %d",target);
        ack=panel(cmd)!=target;
    }
    int volume=sound(-1),raw=panel("brightness");
    s->volume=volume>=0 && volume<=100 ? volume:-1;
    s->brightness_control=raw!=-1;
    s->brightness=raw>=0 ? (raw*100+127)/255:-1;
    if(ack || (command.op==VOLUME && s->volume!=command.percent) ||
       (command.op==BRIGHTNESS && raw!=target)) s->failed=command.op;
}

static sample_t sample(void) {
    sample_t s=unavailable;
    time_t now=wall_clock();
    struct tm t;
    if(now>0 && localtime_r(&now,&t) && t.tm_year>=100 && t.tm_year<=8099) {
        strftime(s.clock,sizeof(s.clock),"%H:%M",&t);
        strftime(s.date,sizeof(s.date),"%Y-%m-%d",&t);
    }
    uint8_t data[3];
    if(power(data)==3 && data[0] && data[2]<=100) {
        s.battery=data[2];
        s.charging=!!data[1];
    }
    char *raw=dev_cmd("/dev/net0","ip");
    network(s.network,raw);
    free(raw);
    read_controls(&s,(command_t){0});
    return s;
}

#ifndef SERVICE_HOST_TEST
/* Traditional ipc_call can retry indefinitely. The helper's main task
 * supervises this thread, so no PID-based signal or timeout in the
 * compositor is necessary to interrupt a stalled device. */
static uint64_t progress;
static int done;
static void *collect(void *arg) {
    channel_t *page=arg;
    sample_t s=unavailable;
    uint64_t due=0;
    while(!__atomic_load_n(&page->stop,__ATOMIC_ACQUIRE)) {
        __atomic_store_n(&progress,kernel_tic_ms(0),__ATOMIC_RELEASE);
        if(__atomic_load_n(&page->ready,__ATOMIC_ACQUIRE)) { usleep(50000); continue; }
        int update=0;
        if(kernel_tic_ms(0)>=due) {
            s=sample();
            due=kernel_tic_ms(0)+SAMPLE_MS;
            update=1;
        }
        for(int op=PREFS;op<=BRIGHTNESS;op++) {
            int value=__atomic_exchange_n(&page->request[op],0,__ATOMIC_ACQ_REL);
            if(value<=0 || value>(op==PREFS ? PREF_MASK+1:101)) continue;
            if(op==PREFS) {
                if(!prefs_save(value-1)) klog("SHELL_PREFS_SAVED\n");
                else s.failed=PREFS;
            } else read_controls(&s,(command_t){op,value-1});
            update=1;
            break;
        }
        if(__atomic_load_n(&page->spaces_ready,__ATOMIC_ACQUIRE)) {
            static space_record_t prefs;
            prefs=page->spaces;
            __atomic_store_n(&page->spaces_ready,0,__ATOMIC_RELEASE);
            if(!space_save(&prefs)) klog("P14_PREFS_SAVED\n");
            else s.failed=PREFS;
            update=1;
        }
        if(update) {
            page->sample=s;
            __atomic_store_n(&page->ready,1,__ATOMIC_RELEASE);
            s.failed=0;
        }
        usleep(50000);
    }
    __atomic_store_n(&done,1,__ATOMIC_RELEASE);
    return NULL;
}

int services_worker(int argc,char **argv) {
    if(argc!=5) return 1;
    int id=atoi(argv[2]),parent=atoi(argv[3]);
    uint32_t uuid=strtoul(argv[4],NULL,10);
    if(id<=0 || parent<=0 || !uuid || getppid()!=parent || !proc_check_uuid(parent,uuid)) return 1;
    channel_t *page=shmat(id,NULL,0);
    if(page==(void*)-1) return 1;
    pthread_t thread;
    __atomic_store_n(&progress,kernel_tic_ms(0),__ATOMIC_RELEASE);
    if(pthread_create(&thread,NULL,collect,page)) { shmdt(page); return 1; }
    while(!__atomic_load_n(&done,__ATOMIC_ACQUIRE)) {
        if(!proc_check_uuid(parent,uuid)) _exit(0);
        uint64_t last=__atomic_load_n(&progress,__ATOMIC_ACQUIRE);
        if(kernel_tic_ms(0)-last>STALE_MS) _exit(2);
        usleep(100000);
    }
    pthread_join(thread,NULL);
    shmdt(page);
    return 0;
}

void services_init(const char *exe) {
    if(!exe || !*exe || channel) return;
    int id=shmget(IPC_PRIVATE,sizeof(channel_t),0600);
    if(id<=0) return;
    channel_t *page=shmat(id,NULL,0);
    if(page==(void*)-1) { shmctl(id,IPC_RMID,NULL); return; }
    memset(page,0,sizeof(*page));
    int parent=getpid();
    uint32_t uuid=proc_get_uuid(parent);
    int pid=fork();
    if(pid==0) {
        /* No console or compositor descriptors in the helper. The
         * listener does not exist yet. Exec gets a separate command. */
        for(int i=0;i<MAX_OPEN_FILE_PER_PROC;i++) close(i);
        char cmd[128];
        snprintf(cmd,sizeof(cmd),"ewwayd services %d %d %u",id,parent,uuid);
        proc_exec_with_cmdline(exe,cmd);
        _exit(1);
    }
    if(pid<0) { shmdt(page); return; }
    worker_pid=pid;
    received=next_reap=0;
    channel=page;
    last_sample=kernel_tic_ms(0);
}

int services_tick(void) {
    send_spaces();
    uint64_t now=kernel_tic_ms(0);
    if(channel && __atomic_load_n(&channel->ready,__ATOMIC_ACQUIRE)) {
        sample_t s=channel->sample;
        __atomic_store_n(&channel->ready,0,__ATOMIC_RELEASE);
        s.clock[sizeof(s.clock)-1]=s.date[sizeof(s.date)-1]=s.network[sizeof(s.network)-1]=0;
        publish(&s);
        last_sample=now;
        next_reap=0;
        if(!received) {
            klog("WL_SERVICES_READY time=%d battery=%d network=%d volume=%d brightness=%d\n",
                 !!state.clock[0],state.battery>=0,!!state.network[0],
                 state.volume>=0,state.brightness_control);
            received=1;
        }
    }
    if(channel && now-last_sample>STALE_MS && now>=next_reap) {
        publish(&unavailable);
        if(received) services_notify("System","Device status unavailable");
        received=0;
        if(waitpid(worker_pid,NULL,WNOHANG)!=0) services_child_close();
        next_reap=now+500;
    }
    int changed=dirty;
    dirty=0;
    return changed;
}

void services_child_close(void) {
    if(channel) shmdt(channel);
    channel=NULL;
}

void services_finish(void) {
    if(!channel) return;
    __atomic_store_n(&channel->stop,1,__ATOMIC_RELEASE);
    services_child_close();
}

static int adjust(int op,int percent) {
    if(!channel || next_reap || percent<0 || percent>(op==PREFS ? PREF_MASK:100)) return -1;
    __atomic_store_n(&channel->request[op],percent+1,__ATOMIC_RELEASE);
    return 0;
}

int services_save_spaces(const space_record_t *value) {
    if(!channel || next_reap || !space_valid(&value->prefs)) return -1;
    latest=*value;
    pending_spaces=1;
    send_spaces();
    return 0;
}

int services_save(unsigned value) {
    return value<=PREF_MASK ? adjust(PREFS,value):-1;
}

int services_set_volume(int percent) {
    return state.volume>=0 ? adjust(VOLUME,percent):-1;
}

int services_set_brightness(int percent) {
    return state.brightness_control ? adjust(BRIGHTNESS,percent):-1;
}
#endif
#else
int services_worker(int argc,char **argv) { return 1; }
int services_tick(void) { return 0; }
void services_init(const char *exe) {}
void services_child_close(void) {}
void services_finish(void) {}
int services_save(unsigned value) { return -1; }
int services_save_spaces(const space_record_t *value) { return -1; }
int services_set_volume(int percent) { return -1; }
int services_set_brightness(int percent) { return -1; }
#endif
