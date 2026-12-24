#include <strings.h>
#include "UI.h"
#include "Bookmarks.h"
#include <ewoksys/proc.h>
#include <ewoksys/sys.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vdevice.h>
#include <x/x.h>
#include <ctype.h>
#include <stdio.h>
#ifdef EWOK_SETTINGS_FIXTURE
#include "Fixture.h"
#endif

namespace {
using std::string;
using std::vector;
const char* dim = "text-[#74747a]";
const char* unavailable = "Unavailable";

string number(int n) {
    char buf[24];
    snprintf(buf,sizeof buf,"%d",n);
    return buf;
}

struct AP {
    string ssid, bssid, auth;
    int channel=0, rssi=0;
    explicit AP(json_var_t* o) {
        ssid=SettingsJson::text(o,"ssid","");
        bssid=SettingsJson::text(o,"bssid","");
        auth=SettingsJson::text(o,"auth","");
        channel=json_get_int_def(o,"channel",0);
        rssi=json_get_int_def(o,"rssi",0);
    }
    explicit AP(const string& s=""):ssid(s){}
    string key() const { return bssid.empty()?ssid:bssid; }
};

struct Device { string address,name; bool paired,connected; };
struct Interface { string ip,mask,gateway,broadcast,mac; };
struct Snapshot {
    bool available=false,online=false,ready=false,scanning=false,charging=false;
    int percent=-1;
    AP current;
    string state,ip,machine,arch,cores,memory,uptime;
    vector<AP> aps;
    vector<Device> devices;
    vector<Interface> interfaces;
};

Snapshot data;
Bookmarks saved;
string page,detail,error;
bool opened=false,automatic=true;
int ticks=0,pending=0;

string request(const char* cmd) {
#ifdef EWOK_SETTINGS_FIXTURE
    return fixtureReply(page.c_str(),cmd);
#else
    const char* path=page=="wifi"?"/dev/wl0":page=="bluetooth"?"/dev/bt0":"/dev/net0";
    char* reply=dev_cmd(path,cmd);
    string text=reply?reply:"";
    free(reply);
    return text;
#endif
}

bool addressValid(const string& address) {
    if (address.size()!=17) return false;
    for (unsigned i=0;i<17;i++)
        if (i%3==2?address[i]!=':':!isxdigit((unsigned char)address[i])) return false;
    return true;
}

void readDevices(const string& raw) {
    size_t pos=0;
    while (pos<raw.size()) {
        size_t end=raw.find('\n',pos);
        string line=raw.substr(pos,end-pos);
        pos=end==string::npos?raw.size():end+1;
        size_t start=line.find(": device "),name=line.find(" name=");
        if (start==string::npos || name==string::npos || name<start+26) continue;
        string address=line.substr(start+9,17);
        if (!addressValid(address)) continue;
        string title=line.substr(name+6),flags=line.substr(0,name);
        data.devices.push_back({address,title.empty()||title=="-"?address:title,
            flags.find("paired=1")!=string::npos,flags.find("connected=1")!=string::npos});
    }
}

void refresh() {
    data=Snapshot();
    if (page=="wifi") {
        auto s=SettingsJson::parse(request("state").c_str(),'{');
        if (!s) return;
        data.state=SettingsJson::text(s,"state","");
        if (data.state.empty()) {
            json_var_unref(s);
            return;
        }
        data.available=true;
        data.current=AP(s);
        data.online=data.state=="connected";
        data.ip=SettingsJson::text(s,"ip",unavailable);
        for (size_t i=0;i<data.state.size();++i) if (data.state[i]=='_') data.state[i]=' ';
        json_var_unref(s);
        auto list=SettingsJson::parse(request("list").c_str(),'[');
        if (!list) return;
        for (unsigned i=0;i<json_var_array_size(list);++i) {
            auto ap=json_var_array_get_var(list,i);
            if (ap && SettingsJson::text(ap,"ssid",nullptr)) data.aps.push_back(AP(ap));
        }
        json_var_unref(list);
    } else if (page=="bluetooth") {
        string state=request("state");
        data.available=state.find("powered=")!=string::npos;
        data.online=state.find("powered=1")!=string::npos;
        data.ready=state.find("ready=1")!=string::npos;
        data.scanning=state.find("scanning=1")!=string::npos;
        if (data.online) readDevices(request("devices"));
    } else if (page=="network") {
        auto list=SettingsJson::parse(request("ip").c_str(),'[');
        if (!list) return;
        data.available=true;
        for (unsigned i=0;i<json_var_array_size(list);++i) {
            auto n=json_var_array_get_var(list,i);
            if (!n) continue;
            string ip=SettingsJson::text(n,"ip","");
            if (ip.empty()) continue;
            if (ip!="0.0.0.0" && ip.find("127.")!=0) data.online=true;
            data.interfaces.push_back({ip,SettingsJson::text(n,"netmask",unavailable),
                SettingsJson::text(n,"gateway",unavailable),SettingsJson::text(n,"broadcast",unavailable),
                SettingsJson::text(n,"mac",unavailable)});
        }
        json_var_unref(list);
    } else if (page=="battery") {
#ifdef EWOK_SETTINGS_FIXTURE
        data.charging=true;
        data.percent=78;
#else
        sys_info_t sys={};
        if (sys_get_sys_info(&sys)<0 || !strcmp(sys.machine,"virt")) return;
        int fd=open("/dev/power0",O_RDONLY);
        if (fd<0) return;
        uint8_t buf[3];
        int n=read(fd,buf,3);
        close(fd);
        if (n!=3 || !buf[0] || buf[2]>100) return;
        data.percent=buf[2];
        data.charging=buf[1];
#endif
        data.available=true;
    } else if (page=="general") {
        sys_info_t sys={};
        sys_state_t state={};
        if (sys_get_sys_info(&sys)<0 || (int)syscall1(SYS_GET_SYS_STATE,(ewokos_addr_t)&state)<0) return;
        data.available=true;
        data.machine=sys.machine;
        data.arch=sys.arch;
        data.cores=number(sys.cores);
        uint64_t size=sys.total_usable_mem_size?sys.total_usable_mem_size:sys.total_phy_mem_size;
        data.memory=number((size+524288)/1048576)+" MB";
        unsigned t=state.kernel_usec/1000000;
        data.uptime=number(t/3600)+"h "+number(t/60%60)+"m "+number(t%60)+"s";
    }
}

bool launch(const char* path) {
    if (access(path,F_OK)) return false;
    if (!x_set_top_app(path)) return true;
    int pid=fork();
    if (!pid) {
        proc_detach();
        setenv("X_APP_NAME",path,1);
        proc_exec(path);
        _exit(127);
    }
    return pid>0;
}

bool command(const string& cmd) {
    bool valid=cmd=="scan";
    if (page=="bluetooth") {
        valid=valid || cmd=="stop" || cmd=="open" || cmd=="close";
        const char* verbs[]={"pair ","unpair ","connect ","disconnect "};
        for (auto verb:verbs)
            if (cmd.find(verb)==0 && addressValid(cmd.substr(strlen(verb)))) valid=true;
    } else if (page!="wifi") return false;
    if (!valid) return false;
    string response=request(cmd.c_str());
    for (size_t i=0;i<response.size();++i) response[i]=tolower((unsigned char)response[i]);
    const char* failures[]={"fail","error","busy","usage:","not_ready","unknown"};
    for (auto token:failures) if (response.find(token)!=string::npos) return false;
    return !response.empty();
}
}

void pageEnter(const char* id) {
    if (page.empty()) saved.load();
    page=id;
    detail="";
    error="";
    opened=false;
    ticks=pending=0;
    refresh();
}

bool pageTick() {
    ++ticks;
    if (pending) --pending;
    if (automatic ? ticks%3!=0 : !pending || (pending!=11 && pending!=7 && pending!=1)) return false;
    refresh();
    return true;
}

void pageAction(const char* action) {
    string cmd=action;
    if (cmd=="automatic") { automatic=!automatic; return; }
    if (cmd=="details") { opened=!opened; return; }
    if (cmd.find("toggle:")==0) { detail=detail==cmd.substr(7)?"":cmd.substr(7); return; }
    error="";
    if (cmd.find("add:")==0 || cmd.find("del:")==0) {
        if (saved.change(cmd.substr(4),cmd[0]=='a')) detail="";
        else error="Could not save networks.";
        return;
    }
    bool ok=true;
    if (cmd=="manage") ok=launch("/apps/setup/setup");
    else if (cmd=="monitor") ok=launch("/apps/xprocs/xprocs");
    else if (cmd!="refresh") {
        ok=command(cmd);
        if (ok && !automatic) pending=12; // Poll discovery after 1, 5 and 11 seconds.
    }
    if (!ok) error="Request failed. Try again.";
    refresh();
}


namespace {
class Panel {
    UI& ui;
    int x,w,y=6;

    void heading(const string& title,const char* button=nullptr,const char* action=nullptr) {
        ui.label(title.c_str(),x+10,y+28,w-(button?106:20),14,"font-bold text-[#28282c]");
        if (button) ui.button(button,action,x+w-84,y+28,82);
        y+=50;
    }
    void card(int n,int row=41) {
        ui.box(x,y,w,n*row,"bg-[#f6f6f7]",12);
        for (int i=1;i<n;++i) ui.box(x+11,y+i*row,w-22,1,"bg-[#e7e7e9]");
    }
    void info(const char* name,const string& value) {
        int split=w*42/100;
        ui.label(name,x+12,y+21,split-12);
        ui.label(value.empty()?unavailable:value.c_str(),x+split,y+21,w-split-12,13,dim,"right");
        y+=41;
    }
    void jump(const char* id,const char* title) {
        ui.hit((string("nav:")+id).c_str(),x,y,w,41);
        ui.icon(id,x+12,y+21,23);
        ui.label(title,x+46,y+21,w-78);
        ui.icon("next",x+w-26,y+21,15);
        y+=41;
    }
    void hero(const char* title,const char* subtitle,const string& status,bool ok) {
        card(1,111);
        ui.icon(page.c_str(),x+12,y+33,30);
        ui.label(title,x+53,y+23,w-153,16,"font-semibold text-[#242426]");
        ui.label(subtitle,x+53,y+44,w-152,13,dim);
        if (data.available && page=="wifi") ui.button("Scan","scan",x+w-79,y+33,67);
        else if (data.available && page=="bluetooth")
            ui.control(data.online,data.online?"close":"open",x+w-56,y+33);
        else ui.button("Refresh","refresh",x+w-91,y+33,79);

        ui.box(x+11,y+65,w-22,1,"bg-[#e7e7e9]");
        ui.box(x+14,y+83,10,10,ok?"bg-[#34c759]":"bg-[#aeaeb3]",5);
        bool extra=(page=="wifi" && data.available) || page=="general";
        ui.label(status.c_str(),x+32,y+88,w-(extra?145:43),14,dim);
        if (page=="general") ui.button("Processes","monitor",x+w-112,y+88,100);
        else if (extra) ui.button(data.online?(opened?"Hide":"Details..."):"Join...",
            data.online?"details":"manage",x+w-112,y+88,100);
        y+=120;
        if (!error.empty()) {
            ui.label(error.c_str(),x+10,y+12,w-20,13,"text-red-600");
            y+=24;
        }
    }

    void networkRows(bool remembered) {
        heading(remembered?"Remembered Networks":"Other Networks");
        vector<AP> entries;
        if (remembered) {
            for (const auto& name:saved.names) {
                AP ap(name);
                for (const auto& visible:data.aps) {
                    if (visible.ssid==name) { ap=visible; break; }
                }
                entries.push_back(ap);
            }
        } else {
            for (const auto& ap:data.aps)
                if (!saved.contains(ap.ssid)) entries.push_back(ap);
        }
        int rows=entries.size();
        for (const auto& ap:entries) if (!detail.empty() && detail==ap.key()) rows++;
        card(rows?rows:1);
        if (!rows) {
            ui.label(remembered?"No remembered networks":data.available?"No nearby networks found":"Wi-Fi is unavailable",
                x+14,y+21,w-28,13,dim);
            y+=41;
        }
        for (const auto& ap:entries) {
            bool visible=!remembered;
            if (!visible) for (const auto& found:data.aps) if (found.ssid==ap.ssid) { visible=true; break; }
            const auto& current=data.current;
            ui.hit(("toggle:"+ap.key()).c_str(),x,y,w,41);
            if (data.online && !current.ssid.empty() && current.ssid==ap.ssid &&
                (ap.bssid.empty() || current.bssid.empty() || ap.bssid==current.bssid))
                ui.icon("check",x+11,y+21,16);
            ui.label(ap.ssid.empty()?"Hidden Network":ap.ssid.c_str(),x+32,y+21,w-134);
            if (!ap.auth.empty() && strcasecmp(ap.auth.c_str(),"open")) ui.icon("lock",x+w-83,y+21,14);
            if (visible) ui.icon("signal",x+w-59,y+21,19);
            ui.icon("more",x+w-30,y+21,19);
            y+=41;
            if (detail.empty() || detail!=ap.key()) continue;
            string summary=visible?ap.auth:"Out of range";
            if (ap.channel) summary+="  Ch "+number(ap.channel);
            if (ap.rssi) summary+="  "+number(ap.rssi)+" dBm";
            ui.label(summary.c_str(),x+13,y+21,w-128,12,dim);
            if (!ap.ssid.empty()) ui.button(remembered?"Remove":"Remember",
                ((remembered?"del:":"add:")+ap.ssid).c_str(),x+w-109,y+21,97);
            y+=41;
        }
        y+=9;
    }

    void wifi() {
        const AP& ap=data.current;
        string status=data.available?data.state:"No Wi-Fi adapter detected";
        if (data.online) status=ap.ssid.empty()?"Connected":"Connected to "+ap.ssid;
        hero("Wi-Fi",w<410?"Choose a network.":"Choose a wireless network to join.",status,data.online);
        if (data.online) {
            if (opened) {
                card(6);
                info("Network Name",ap.ssid.empty()?"Hidden Network":ap.ssid);
                info("Security",ap.auth.empty()?"Unknown":ap.auth);
                info("Signal",ap.rssi?number(ap.rssi)+" dBm":"Unknown");
                info("Channel",ap.channel?number(ap.channel):"Unknown");
                info("Access Point",ap.bssid.empty()?"Unknown":ap.bssid);
                info("IP Address",data.ip);
                y+=9;
            }
            ui.button("Join...","manage",x+w-80,y+13,80);
            y+=31;
        }
        networkRows(true);
        networkRows(false);
        heading("Connection");
        card(1);
        jump("network","Network Details");
        y+=9;
    }

    void bluetooth() {
        const char* status=!data.available?"No Bluetooth adapter detected":!data.online?"Off":
            !data.ready?"Starting...":data.scanning?"Searching...":"On";
        hero("Bluetooth",w<430?"Connect a device.":"Connect a keyboard, mouse or headset.",
            status,data.ready && data.online);
        for (int group=0;group<2;++group) {
            bool paired=group==0;
            const char* scan=data.scanning?"Stop":"Scan";
            heading(paired?"My Devices":"Nearby Devices",!paired && data.ready?scan:nullptr,
                data.scanning?"stop":"scan");
            int rows=0;
            for (const auto& d:data.devices)
                if (d.paired==paired) rows+=detail==d.address?3:1;
            card(rows?rows:1);
            if (!rows) {
                ui.label(paired?"No paired devices":"No nearby devices",x+14,y+21,w-28,13,dim);
                y+=41;
            }
            for (const auto& d:data.devices) {
                if (d.paired!=paired) continue;
                ui.hit(("toggle:"+d.address).c_str(),x,y,w,41);
                ui.label(d.name.c_str(),x+13,y+21,w-144);
                ui.label(d.connected?"Connected":paired?"Paired":"Available",x+w-125,y+21,87,13,
                    d.connected?"text-green-700":dim,"right");
                ui.icon("more",x+w-30,y+21,19);
                y+=41;
                if (detail!=d.address) continue;
                info("Address",d.address);
                ui.button(paired?"Unpair":"Pair",((paired?"unpair ":"pair ")+d.address).c_str(),x+w-207,y+21,86);
                ui.button(d.connected?"Disconnect":"Connect",
                    ((d.connected?"disconnect ":"connect ")+d.address).c_str(),x+w-112,y+21,100);
                y+=41;
            }
            y+=9;
        }
    }

    void network() {
        hero("Network",w<430?"View IP addresses.":"View addresses and connection details.",
            data.online?"IP address assigned":data.available?"No active connection":"Network service unavailable",data.online);
        int index=0;
        for (const auto& n:data.interfaces) {
            ++index;
            heading(n.ip.find("127.")==0?"Loopback":"Interface "+number(index));
            card(5);
            info("IP Address",n.ip);
            info("Subnet Mask",n.mask);
            info("Router",n.gateway);
            info("Broadcast",n.broadcast);
            info("MAC Address",n.mac);
            y+=9;
        }
        heading("Wireless");
        card(2);
        jump("wifi","Wi-Fi");
        jump("bluetooth","Bluetooth");
        y+=9;
    }

    void battery() {
        hero("Battery",w<430?"Check charge level.":"Check battery level and charging status.",
            data.available?(data.charging?"Charging":"Not charging"):"Battery data unavailable",data.available);
        heading("Battery Level");
        card(1,74);
        ui.label(data.available?(number(data.percent)+"%").c_str():unavailable,
            x+14,y+23,w-28,16,"font-semibold text-[#27272a]");
        ui.box(x+14,y+45,w-28,12,"bg-[#dedee1]",6);
        if (data.percent>0)
            ui.box(x+14,y+45,(w-28)*data.percent/100,12,data.percent<=20?"bg-red-500":"bg-[#34c759]",6);
        y+=83;
    }

    void general() {
        hero("EwokOS",w<430?"System information.":"System information and performance.",
            data.available?data.machine:"System data unavailable",data.available);
        heading("About");
        card(4);
        info("Architecture",data.arch);
        info("CPU Cores",data.cores);
        info("Memory",data.memory);
        info("Uptime",data.uptime);
        y+=9;
        heading("Hardware");
        card(2);
        jump("network","Network");
        jump("battery","Battery");
        y+=9;
    }
public:
    Panel(UI& frame,int width):ui(frame),x(width<420?12:20),w(width-2*x){}
    int render() {
        if (page=="wifi") wifi();
        else if (page=="bluetooth") bluetooth();
        else if (page=="network") network();
        else if (page=="battery") battery();
        else if (page=="general") general();

        bool manual=!automatic && (page=="wifi" || page=="bluetooth");
        card(manual?2:1);
        ui.label("Refresh automatically",x+13,y+21,w-84);
        ui.control(automatic,"automatic",x+w-56,y+21);
        y+=41;
        if (manual) {
            ui.label("Device status",x+13,y+21,w-112);
            ui.button("Refresh","refresh",x+w-91,y+21,79);
            y+=41;
        }
        return y+27;
    }
};
}

int renderPage(UI& ui,const char*,int width) {
    return Panel(ui,width).render();
}
