/* cc -std=c11 -Wall -Wextra -Werror tests/services_host.c -o /tmp/services-host */
#define _POSIX_C_SOURCE 200809L
#define SERVICE_HOST_TEST
#include <assert.h>
#include <stdint.h>
#include <time.h>

static int sound(int level);
static int power(uint8_t data[3]);
static char *dev_cmd(const char *path,const char *cmd);
static time_t wall_clock(void);
#include "../services.c"

static int volume=80,raw=255,refuse;
static uint8_t battery[3]={1,0,75};
static time_t wall_clock(void) { return 1700000000; }

static int power(uint8_t data[3]) {
    memcpy(data,battery,3);
    return 3;
}

static int sound(int n) {
    if(n<0) return volume;
    if(!refuse) volume=n;
    return 0;
}

static char *dev_cmd(const char *path,const char *cmd) {
    if(!strcmp(path,"/dev/net0")) return strdup("[{\"ip\":\"10.0.2.15\"}]");
    assert(!strcmp(path,"/dev/disp0"));
    int x;
    if(sscanf(cmd,"brightness %d",&x)==1) {
        assert(x>=8 && x<=255);
        if(!refuse) raw=x;
    } else {
        assert(!strcmp(cmd,"brightness"));
        x=raw;
    }
    if(x<0) return x==-2 ? strdup("brightness=unset\n"):NULL;
    char value[32];
    snprintf(value,sizeof(value),"brightness=%d\n",x);
    return strdup(value);
}

int main(void) {
    char ip[32]={0};
    network(ip,"[{\"ip\":\"10.0.0.256\"}]");
    network(ip,"[{\"ip\":\"10.0.0.1\"},]");
    network(ip,"[{\"ip\":\"10.0.0.1\",\"ip\":\"10.0.0.1\"}]");
    network(ip,"[{\"ip\":\"10.0.0.1\"}] junk");
    network(ip,"[{\"netmask\":\"255.255.0.0\"}]");
    assert(!*ip);
    network(ip,"[{\"ip\":\"127.0.0.1\"},{\"ip\":\"0.0.0.0\"}]");
    assert(!strcmp(ip,"Offline"));
    network(ip," [ { \"ip\": \"127.0.0.1\" },{\"mac\":\"aa:bb\",\"ip\":\"192.168.58.103\"}]\n");
    assert(!strcmp(ip,"192.168.58.103"));
    assert(level(NULL)==-1 && level("brightness=256")==-1 && level("brightness=1a")==-1);
    sample_t s=sample();
    publish(&s);
    assert(state.battery==75 && !state.unread && state.volume==80 && state.brightness==100);
    assert(!strcmp(state.network,"10.0.2.15") && state.clock[0]);
    raw=-2;
    battery[2]=15;
    s=sample();
    publish(&s);
    publish(&s);
    assert(state.brightness<0 && state.brightness_control && state.unread==1);
    battery[1]=1;
    s=sample();
    publish(&s);
    assert(state.unread==2 && !strcmp(state.notices[0].title,"Power"));
    battery[2]=112;
    volume=110;
    raw=-1;
    s=sample();
    assert(s.volume<0 && s.battery<0 && s.brightness<0 && !s.brightness_control);
    read_controls(&s,(command_t){BRIGHTNESS,0});
    assert(raw==8 && s.brightness==3 && !s.failed);
    read_controls(&s,(command_t){VOLUME,18});
    assert(s.volume==18 && !s.failed);
    refuse=1;
    read_controls(&s,(command_t){BRIGHTNESS,42});
    assert(s.failed==BRIGHTNESS && s.brightness==3);
    read_controls(&s,(command_t){VOLUME,42});
    assert(s.failed==VOLUME && s.volume==18);
    services_clear();
    for(int i=0;i<12;i++) publish(&s);
    assert(state.unread==SERVICE_NOTICES && state.count==SERVICE_NOTICES);
    services_read();
    assert(!state.unread && state.count==SERVICE_NOTICES);
    s.failed=PREFS;
    publish(&s);
    assert(state.unread==1 && !strcmp(state.notices[0].title,"Desktop"));
    services_clear();
    assert(!state.unread && !state.count && !*state.notices[0].body);
    puts("PASS battery, network, backlight floor, malformed data, refused writes and notice history");
}
