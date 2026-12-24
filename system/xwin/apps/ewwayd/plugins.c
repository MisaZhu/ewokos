/* One bounded, declarative NSH status slot. Never load code, paths, actions
 * or IPC names from a package. All mutations are local seat operations. */
#include "plugins.h"
#include "prefs.h"
#include "services.h"
#ifndef EW_PREFS_HOST_TEST
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#endif

static const char primary[]=".ewwayd-plugin-v1", backup[]=".ewwayd-plugin-v1.bak";
static const char exchange[]="Plugins.json";
static const plugin_t example={
    .id="desk.clock",.label="Local",.alias="Notebook",.app="notes",.accent="#935322",
    .version=1,.permissions=PL_CLOCK|PL_APP|PL_THEME,.enabled=1
};
static plugin_t slot;
static const char *message="Not installed";
static unsigned long long next_sample;
static int misses;
enum { LIMIT=512 };

const plugin_t *plugins_get(void) { return slot.version ? &slot:NULL; }
const char *plugins_status(void) { return message; }

int plugins_allowed(int permission) {
    return slot.enabled && !slot.fault && permission>0 &&
           !(permission&(permission-1)) && (slot.permissions&permission)!=0;
}

static const char *spaces(const char *s) {
    while(*s==' ' || *s=='\n' || *s=='\r' || *s=='\t') ++s;
    return s;
}

/* Fixed vocabulary, printable ASCII without escapes. Reject duplicate
 * keys, unknown fields, truncation, floats and noncanonical integers. */
static int string(const char **cursor,char *out,int size) {
    const char *s=*cursor;
    if(*s++!='"') return 0;
    while(*s!='"') {
        if(*s<32 || *s>126 || *s=='\\' || --size<1) return 0;
        *out++=*s++;
    }
    *out=0;
    *cursor=s+1;
    return 1;
}

static int parse(const char *s,plugin_t *result) {
    plugin_t p={0};
    char source[12]={0};
    int api=0,seen=0;
    const char *names[]={"id","label","source","app","alias","accent","api","version","enabled","permissions"};
    char *strings[]={p.id,p.label,source,p.app,p.alias,p.accent};
    int lengths[]={sizeof(p.id),sizeof(p.label),sizeof(source),sizeof(p.app),sizeof(p.alias),sizeof(p.accent)};
    int *numbers[]={&api,&p.version,&p.enabled,&p.permissions};
    s=spaces(s);
    if(*s++!='{') return 0;
    for(;;) {
        char key[16];
        s=spaces(s);
        if(!string(&s,key,sizeof(key))) return 0;
        int i=0;
        while(i<10 && strcmp(names[i],key)) ++i;
        if(i==10 || (seen&(1<<i))) return 0;
        seen|=1<<i;
        s=spaces(s);
        if(*s++!=':') return 0;
        s=spaces(s);
        if(i<6) {
            if(!string(&s,strings[i],lengths[i])) return 0;
        } else {
            if(*s<'0' || *s>'9' || (*s=='0' && s[1]>='0' && s[1]<='9')) return 0;
            int n=0;
            while(*s>='0' && *s<='9') {
                n=n*10+*s++-'0';
                if(n>65535) return 0;
            }
            *numbers[i-6]=n;
        }
        s=spaces(s);
        if(*s=='}') break;
        if(*s++!=',') return 0;
    }
    if(*spaces(s+1) || api!=1 || !p.version || p.enabled>1 ||
       !(seen&(1<<8)) || !p.label[0] || p.id[0]<'a' || p.id[0]>'z' ||
       strspn(p.id,"abcdefghijklmnopqrstuvwxyz0123456789.-")!=strlen(p.id)) return 0;
    int required=!strcmp(source,"clock") ? PL_CLOCK:!strcmp(source,"battery") ? PL_BATTERY:0;
    if(!required || !!*p.app!=!!*p.alias) return 0;
    if(*p.app) required|=PL_APP;
    if(*p.accent) required|=PL_THEME;
    if(p.permissions!=required || !plugins_assets_validate(&p)) return 0;
    *result=p;
    return 1;
}

static int path_for(const char *name,char path[160]) {
    session_info_t user;
    if(!prefs_home(&user)) return 0;
    int n=snprintf(path,160,"%s/%s",user.home,name);
    return n>0 && n<160;
}

static int safe(const struct stat *st) {
    return S_ISREG(st->st_mode) && st->st_uid==getuid() && !(st->st_mode&022);
}

static int read_file(const char *path,char data[LIMIT]) {
    struct stat st;
    if(lstat(path,&st) || !safe(&st) || st.st_size<1 || st.st_size>=LIMIT) return 0;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return 0;
    int n=read(fd,data,LIMIT);
    close(fd);
    if(n!=st.st_size || memchr(data,0,n)) return 0;
    data[n]=0;
    return n;
}

static int load(const char *name,plugin_t *p) {
    char data[LIMIT],path[160];
    if(!path_for(name,path) || !read_file(path,data)) return 0;
    /* Explicit tombstones never fall through to older installed state. */
    if(name!=exchange && !strcmp(data,"null\n")) { *p=(plugin_t){0}; return 1; }
    return parse(data,p);
}

static int store(const char *name,const plugin_t *p) {
    char data[LIMIT]="null\n",check[LIMIT],path[160];
    struct stat st;
    if(!path_for(name,path)) return 0;
    int create=lstat(path,&st)!=0;
    if(!create && !safe(&st)) return 0;
    int n=(int)strlen(data);
    if(p->version) n=snprintf(data,LIMIT,
        "{\"api\":1,\"id\":\"%s\",\"version\":%d,\"enabled\":%d,\"source\":\"%s\","
        "\"permissions\":%d,\"label\":\"%s\",\"app\":\"%s\",\"alias\":\"%s\",\"accent\":\"%s\"}\n",
        p->id,p->version,p->enabled,(p->permissions&PL_CLOCK) ? "clock":"battery",
        p->permissions,p->label,p->app,p->alias,p->accent);
    if(n<=0 || n>=LIMIT) return 0;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:O_TRUNC),0600);
    if(fd<0) return 0;
    int written=write(fd,data,n);
    return !close(fd) && written==n && read_file(path,check)==n && !memcmp(data,check,n);
}

static void publish(const plugin_t *p,const char *status) {
    slot=*p;
    message=status;
    next_sample=0;
    misses=0;
    int live=slot.enabled && !slot.fault;
    plugins_assets_set(live ? &slot:NULL);
    klog("P19_STATE version=%d enabled=%d fault=%d subscriptions=%d rights=%d\n",
        slot.version,slot.enabled,slot.fault,live,live ? slot.permissions:0);
}

void plugins_init(void) {
    plugin_t p={0};
    if(load(primary,&p)) publish(&p,p.version ? "Loaded":"Not installed");
    else if(load(backup,&p)) publish(&p,"Recovered last good");
    else publish(&p,"Not installed");
}

static int reject(const char *status) {
    message=status;
    klog("P19_REJECT %s\n",status);
    return 0;
}

int plugins_action(int op) {
    plugin_t p=slot;
    const char *status="Enabled";
    if(op==PL_INSTALL) {
        if(p.version) return reject("Remove current module first");
        p=example;
        status="Installed";
    } else if(op==PL_IMPORT || op==PL_RESTORE) {
        if(!load(op==PL_IMPORT ? exchange:backup,&p) || !p.version)
            return reject("Invalid package or permissions");
        if(slot.version && (strcmp(p.id,slot.id) || p.version<slot.version))
            return reject("Identity or downgrade denied");
        status=op==PL_IMPORT ? "Imported":"Restored last good";
    } else if(!slot.version) return reject("Install or import first");
    else if(op==PL_UPDATE) {
        if(strcmp(p.id,example.id) || p.version!=1 || p.permissions!=example.permissions)
            return reject("No bundled update");
        p.version=2;
        strcpy(p.label,"Time");
        status="Updated";
    } else if(op==PL_ENABLE) p.enabled=1;
    else if(op==PL_DISABLE) { p.enabled=0; status="Disabled"; }
    else if(op==PL_REMOVE) { p=(plugin_t){0}; status="Removed"; }
    else if(op==PL_EXPORT) {
        if(!store(exchange,&p)) return reject("Cannot export Plugins.json");
        message="Exported ~/Plugins.json";
        return 1;
    } else return reject("Unknown operation");
    p.fault=0;
    if(p.version && !plugins_assets_validate(&p)) return reject("Asset denied");
    /* EwokOS rename copies then unlinks. Preserve the last valid state
     * across interrupted writes, verify primary, then refresh its mirror.
     * Remove clears the backup first to avoid resurrection on corruption. */
    if(!store(backup,p.version ? &slot:&p) || !store(primary,&p))
        return reject("Write failed");
    int mirrored=!p.version || store(backup,&p);
    publish(&p,mirrored ? status:"Saved without backup");
    return 1;
}

int plugins_tick(void) {
    if(!slot.enabled || slot.fault) return 0;
    unsigned long long now=kernel_tic_ms(NULL);
    if(now<next_sample) return 0;
    next_sample=now+1000;
    const service_state_t *s=services_get();
    if(plugins_allowed(PL_CLOCK) ? !!s->clock[0]:s->battery>=0) {
        misses=0;
        return 0;
    }
    if(++misses<3) return 0;
    plugin_t failed=slot;
    failed.fault=1;
    publish(&failed,"Source unavailable");
    return 1;
}
