#include "daily.h"
#include <ewoksys/proc.h>
#include <ewoksys/proto.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <sys/wait.h>
#include <time.h>

/* Persistent shell with separate input/output pipes. Only the parent ends
 * are nonblocking. Enter submits an edited line, not arbitrary paste bytes. */
static int reader=-1,writer=-1,child=-1;
static char command[1024],history[1024],queued[1025],output[32768];
static int sent,remaining,used,escape;
static void terminal_close(void) {
    if(reader>=0) close(reader);
    if(writer>=0) close(writer);
    reader=writer=-1;
}
static void terminal_start(void) {
    int in[2],out[2];
    if(pipe(in)) goto fail;
    if(pipe(out)) { close(in[0]); close(in[1]); goto fail; }
    child=fork();
    if(!child) {
        close(in[1]); close(out[0]);
        if(dup2(in[0],0)<0 || dup2(out[1],1)<0 || dup2(out[1],2)<0 ||
           dup2(in[0],VFS_BACKUP_FD0)<0) _exit(1);
        for(int i=3;i<MAX_OPEN_FILE_PER_PROC;i++) if(i!=VFS_BACKUP_FD0) close(i);
        unsetenv("EW_START_TOKEN");
        unsetenv("EW_APP_ID");
        setenv("HOME",ui.home);
        setenv("CONSOLE_ID","wayland");
        proc_exec("/bin/shell");
        _exit(1);
    }
    close(in[0]); close(out[1]);
    writer=in[1]; reader=out[0];
    if(child<0 || fcntl(reader,F_SETFL,O_NONBLOCK) || fcntl(writer,F_SETFL,O_NONBLOCK)) {
        terminal_close();
        goto fail;
    }
    field(COMMAND);
    return;
fail:
    status("Cannot start /bin/shell");
}

static void append(unsigned char ch) {
    if(ch==27) { escape=1; return; }
    if(escape) {
        if(escape==1 && ch=='[') escape=2;
        else if(escape==1 || ch>=64) escape=0;
        return;
    }
    if(ch==8) { used=previous_char(output,used); output[used]=0; return; }
    if(ch=='\t') ch=' ';
    if(ch<' ' && ch!='\n') return;
    if(used+1>=(int)sizeof(output)) {
        int cut=8192;
        while(cut<used && (output[cut]&0xc0)==0x80) cut++;
        memmove(output,output+cut,used-cut);
        used-=cut;
    }
    output[used++]=ch;
    output[used]=0;
}
static void terminal_tick(void) {
    if(writer>=0 && remaining) {
        int n=write(writer,queued+sent,remaining);
        if(n>0) { remaining-=n; sent+=n; }
        else if(n<0 && errno!=EINTR && errno!=EAGAIN) {
            remaining=0;
            status("Shell input closed");
        }
    }
    if(reader<0) return;
    for(int i=0;i<8;i++) {
        char buf[512];
        int n=read(reader,buf,sizeof(buf));
        if(n<=0) {
            if(child>0 && waitpid(child,NULL,WNOHANG)==child) {
                child=-1;
                klog("DAILY_SHELL_REAPED\n");
                terminal_close();
                ui.quitting=1;
            }
            break;
        }
        for(int j=0;j<n;j++) append(buf[j]);
        ui.dirty=1;
    }
}
static void terminal_paint(int w,int h) {
    button(HISTORY,12,10,94,"Recall",SHADE);
    button(CLEAR,112,10,82,"Clear",SHADE);
    button(PASTE,200,10,82,"Paste",SHADE);
    button(SLASH,288,10,48,"/",SHADE);
    button(RUN,w-78,10,66,"Run",GREEN);
    box(12,58,w-24,h-153,NAVY);
    int rows=(h-165)/23,cols=w-50;
    static int starts[sizeof(output)+1];
    int lines=1,n=0;
    for(int i=0;i<used;i=next_char(output,i)) {
        if(output[i]=='\n') { starts[lines++]=i+1; n=0; }
        else {
            int width=advance(output+i);
            if(n+width>cols) { starts[lines++]=i; n=0; }
            n+=width;
        }
    }
    starts[lines]=used;
    if(ui.scroll>lines-rows) ui.scroll=lines-rows;
    if(ui.scroll<0) ui.scroll=0;
    int first=lines-rows-ui.scroll;
    if(first<0) first=0;
    for(int l=first;l<lines && l<first+rows;l++) {
        int end=starts[l+1];
        if(end>starts[l] && output[end-1]=='\n') end--;
        char old=output[end];
        output[end]=0;
        label(22,66+(l-first)*23,w-46,16,daily_theme.terminal_fg,output+starts[l]);
        output[end]=old;
    }
    box(12,h-86,w-24,48,NAVY);
    label(24,h-74,22,18,daily_theme.cursor,"$");
    label(48,h-74,w-72,17,daily_theme.terminal_fg,*command ? tail_text(command,w-72):"Type a command, then press Run");
    footer("Enter to run   /   Up to recall   /   exit to close");
}
static int current[3]={-1,-1,-1},initial[3],known,writable;
static uint64_t query;
static void settings_paint(int w,int h) {
    int x=w-198;
    int gap=(h-96)/3;
    if(gap>94) gap=94;
    label(18,16,w-170,21,INK,"Desktop settings");
    button(RESTORE,w-147,10,132,"Restore",BLUE);
    for(int i=0;i<3;i++) {
        int y=58+gap*i;
        const char *titles[]={"Appearance","Volume","Brightness"};
        box(12,y,w-24,gap-5,WHITE);
        int top=y+(gap-43)/2;
        label(24,top+8,x-35,17,INK,titles[i]);
        char detail[48]="Unavailable";
        int value=current[i];
        if(value>=0) {
            if(!i) snprintf(detail,sizeof(detail),"%s",value ? "Dark":"Light");
            else snprintf(detail,sizeof(detail),"%d%%",value);
        } else if(i==2 && writable) strcpy(detail,"No readback");
        if(x>325) label(x-125,top+10,120,15,MUTED,detail);
        if(!i && known) {
            button(LIGHT,x,top,84,"Light",value==0 ? BLUE:SHADE);
            button(DARK,x+90,top,84,"Dark",value==1 ? BLUE:SHADE);
        } else if(i && ((i==1 && value>=0) || (i==2 && writable && value>=0))) {
            button(i==1 ? VOL_DOWN:BR_DOWN,x,top,84,"- 10",SHADE);
            button(i==1 ? VOL_UP:BR_UP,x+90,top,84,"+ 10",BLUE);
        } else if(x<=325) label(x,top+10,170,15,MUTED,detail);
    }
    footer("Restore returns to the original values.");
}

void tools_settings(const ewwl_event_t *e) {
    if(!ui.focused) return;
    int values[3]={e->dark,e->volume,e->brightness};
    if(!known) memcpy(initial,values,sizeof(initial));
    if(!known || memcmp(values,current,sizeof(values)) || writable!=e->brightness_control) {
        memcpy(current,values,sizeof(current));
        writable=e->brightness_control;
        known=ui.dirty=1;
        klog("DAILY_SETTINGS dark=%d volume=%d brightness=%d\n",current[0],current[1],current[2]);
    }
}
static void settings_action(int id) {
    if(!known) return;
    if(id==RESTORE) {
        for(int i=0;i<3;i++) if(initial[i]>=0 && current[i]!=initial[i] && (i!=2 || writable))
            ewwl_settings(ui.window,i,initial[i]);
    } else if(id==DARK || id==LIGHT) {
        ewwl_settings(ui.window,0,id==DARK);
    } else if(id>=VOL_DOWN && id<=BR_UP) {
        int kind=id<=VOL_UP ? 1:2;
        int v=current[kind]+(id==VOL_UP || id==BR_UP ? 10:-10);
        ewwl_settings(ui.window,kind,v<0 ? 0:v>100 ? 100:v);
    }
    query=kernel_tic_ms(0)+300;
}

static int year,month,day,have_time;
static struct tm now;
static int days(void) {
    static const int lengths[]={31,28,31,30,31,30,31,31,30,31,30,31};
    return lengths[month-1]+(month==2 && year%4==0 && (year%100!=0 || year%400==0));
}
static void today(void) {
    proto_t out;
    PF->init(&out);
    time_t stamp=0;
    if(!dev_cntl("/dev/time",0,NULL,&out) && !proto_read_int(&out))
        stamp=proto_read_int(&out);
    PF->clear(&out);
    have_time=stamp>0 && localtime_r(&stamp,&now) && now.tm_year>=70;
    if(have_time) {
        year=now.tm_year+1900; month=now.tm_mon+1; day=now.tm_mday;
        status("");
    } else {
        if(!year) { year=2000; month=day=1; }
        status("Clock unavailable. Browse dates manually.");
    }
}
static void calendar_paint(int w,int h) {
    const char *names[]={"January","February","March","April","May","June",
                         "July","August","September","October","November","December"};
    const char *week[]={"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    char text[60];
    snprintf(text,sizeof(text),"%s %04d",names[month-1],year);
    label(18,18,w-252,19,INK,text);
    button(PREV,w-228,10,60,"<",SHADE);
    button(TODAY,w-162,10,82,"Today",BLUE);
    button(NEXT,w-74,10,60,">",SHADE);
    int width=(w-24)/7,height=(h-132)/6;
    for(int i=0;i<7;i++) label(24+i*width,66,width-16,15,MUTED,week[i]);
    int y=year-(month<3);
    static const int shift[]={0,3,2,5,0,3,5,1,4,6,2,4};
    int offset=(y+y/4-y/100+y/400+shift[month-1]+1)%7;
    for(int i=1;i<=days();i++) {
        int slot=i+offset-1,x=12+slot%7*width,top=92+slot/7*height;
        int active=have_time && year==now.tm_year+1900 && month==now.tm_mon+1 && i==now.tm_mday;
        hit(ROW+i,x,top,width,height);
        box(x,top,width-4,height-4,i==day ? BLUE:active ? GREEN:WHITE);
        snprintf(text,sizeof(text),"%d",i);
        label(x+10,top+(height-24)/2,width-14,16,i==day ? daily_theme.on_accent:active ? 0xffffffff:INK,text);
    }
    snprintf(text,sizeof(text),"%04d-%02d-%02d    /    %s",year,month,day,week[(offset+day-1)%7]);
    footer(text);
}
void tools_init(void) {
    if(ui.app==TERMINAL) terminal_start();
    else if(ui.app==CALENDAR) today();
}
void tools_tick(void) {
    if(ui.app==TERMINAL) terminal_tick();
    if(ui.app==SETTINGS && ui.focused && kernel_tic_ms(0)>=query) {
        ewwl_settings(ui.window,-1,0);
        query=kernel_tic_ms(0)+1500;
    }
}
void tools_paint(void) {
    int w=ui.g->w,h=ui.g->h;
    if(ui.app==CALENDAR) calendar_paint(w,h);
    if(ui.app==SETTINGS) settings_paint(w,h);
    if(ui.app==TERMINAL) terminal_paint(w,h);
}
void tools_action(int id) {
    if(ui.app==CALENDAR) {
        int index=year*12+month-1;
        if(id==NEXT && index<9999*12+11) index++;
        if(id==PREV && index>12) index--;
        month=index%12+1; year=index/12;
        if(id==TODAY) today();
        if(id>ROW && id<=ROW+days()) day=id-ROW;
        if(day>days()) day=days();
        klog("DAILY_CALENDAR %d %d %d\n",year,month,day);
    } else if(ui.app==SETTINGS) settings_action(id);
    else if(ui.app==TERMINAL) {
        if(id==RUN && !remaining && writer>=0) {
            snprintf(queued,sizeof(queued),"%s\n",command);
            remaining=strlen(queued);
            sent=ui.scroll=0;
            if(*command) strcpy(history,command);
            *command=0;
            status("");
            klog("DAILY_COMMAND\n");
        }
        if(id==SLASH) tools_text("/");
        if(id==HISTORY) strcpy(command,history);
        if(id==CLEAR) { *output=*command=0; used=ui.scroll=0; }
        if(id==PASTE) ewwl_paste(ui.window);
    }
    ui.dirty=1;
}
void tools_text(const char *s) {
    if(ui.app!=TERMINAL) return;
    if(strlen(command)+strlen(s)>=sizeof(command)) { status("Command too long"); return; }
    if(strpbrk(s,"\r\n")) { status("Enter one command at a time"); return; }
    strcat(command,s);
    ui.dirty=1;
}
void tools_key(int code,int mods) {
    if(code==1) { ui.quitting=1; return; }
    if(ui.app==CALENDAR) {
        if(code==105) tools_action(PREV);
        if(code==106) tools_action(NEXT);
    } else if(ui.app==TERMINAL) {
        if(code==28 || code==96) tools_action(RUN);
        if(code==103) tools_action(HISTORY);
        if(code==14) command[previous_char(command,strlen(command))]=0;
        if(mods&EWWL_CTRL && code==47) tools_action(PASTE);
        if(mods&EWWL_CTRL && code==46) ewwl_copy(ui.window,command);
        ui.dirty=1;
    }
}
void tools_finish(void) {
    terminal_close();
    /* EOF lets an idle shell exit normally. Bound teardown for a long
     * foreground command. The kernel stops attached descendants when
     * the parent exits, without risking signalling an already reused pid. */
    for(int i=0;child>0 && i<50;i++) {
        int pid=waitpid(child,NULL,WNOHANG);
        if(pid==child) {
            child=-1;
            klog("DAILY_SHELL_REAPED\n");
            break;
        }
        if(pid<0 && errno!=EINTR) break;
        usleep(10000);
    }
}
