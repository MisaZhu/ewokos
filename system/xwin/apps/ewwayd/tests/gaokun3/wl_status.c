/* A bounded process snapshot. Never emit command lines, titles or pixels. */
#ifndef WL_STATUS_HOST_TEST
#include <procinfo.h>
#include <ewoksys/syscall.h>
#include <ewoksys/session.h>
#include <ewoksys/proc.h>
#include <ewoksys/kernel_tic.h>
#include "../../session-query.h"
static int probe(int *pid,unsigned *uuid) {
    return session_query(0,pid,uuid);
}
#endif
#include <sys/stat.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define EW "/home/misa/wlnative/ewwayd"
#define P4 "/home/misa/wlp4/"
#define EW4 P4 "ewwayd"
#define P5 "/home/misa/wlp5/"
#define EW5 P5 "ewwayd"
#define P6 "/home/misa/wlp6/"
#define EW6 P6 "ewwayd"
#define P7 "/home/misa/wlp7/"
#define EW7 P7 "ewwayd"
#define P8 "/home/misa/wlp8/"
#define EW8 P8 "ewwayd"
#define P9 "/home/misa/wlp9/"
#define EW9 P9 "ewwayd"
#define P10 "/home/misa/wlp10/"
#define EW10 P10 "ewwayd"
#define P11 "/home/misa/wlp11/"
#define P12 "/home/misa/wlp12/"
#define P13 "/home/misa/wlp13/"
#define WLF "/home/misa/wlf/"
#define NSH P4 "wlnsh"
static int prefix(const char *cmd, const char *pattern) {
    size_t n = strlen(pattern);
    return !strncmp(cmd, pattern, n) && (!cmd[n] || cmd[n] == ' ');
}
/* Return the deployment version before normalizing the local snapshot.
 * Match complete executable names, never commands in a similarly named tree. */
static int version(const char *cmd) {
    if(prefix(cmd,P13 "ewwayd") || prefix(cmd,P13 "wlnsh")) return 13;
    if(prefix(cmd,P12 "ewwayd") || prefix(cmd,P12 "wlnsh")) return 12;
    if(prefix(cmd,P11 "ewwayd") || prefix(cmd,P11 "wlnsh")) return 11;
    if(prefix(cmd, WLF "ewwayd") || prefix(cmd,WLF "wlnsh") ||
       prefix(cmd,WLF "daily") || prefix(cmd,WLF "online")) return 10;
    if(prefix(cmd, EW10) || prefix(cmd, P10 "wlnsh") || prefix(cmd, P10 "palette") ||
       prefix(cmd, P10 "daily") || prefix(cmd, P10 "online")) return 10;
    if(prefix(cmd, EW9) || prefix(cmd, P9 "wlnsh") || prefix(cmd, P9 "palette") ||
       prefix(cmd, P9 "daily") || prefix(cmd, P9 "online")) return 9;
    if(prefix(cmd, EW8) || prefix(cmd, P8 "wlnsh") || prefix(cmd, P8 "palette")) return 8;
    if(prefix(cmd, EW7) || prefix(cmd, P7 "wlnsh") || prefix(cmd, P7 "palette")) return 7;
    if(prefix(cmd, EW6) || prefix(cmd, P6 "wlnsh") || prefix(cmd, P6 "palette")) return 6;
    if(prefix(cmd, EW5) || prefix(cmd, P5 "wlnsh") || prefix(cmd, P5 "palette")) return 5;
    if(prefix(cmd, EW4) || prefix(cmd, NSH) || prefix(cmd, P4 "palette")) return 4;
    return 0;
}
/* Only export the fixed mode name. Never log file arguments. */
static const char *const modes[]={"files","terminal","settings","images","editor","calendar",
                                  "network","browser","media"};
enum { MODES=sizeof(modes)/sizeof(*modes) };
static int mode_index(const char *cmd) {
    if(prefix(cmd,P11 "wlnsh --p11") || prefix(cmd,P12 "wlnsh --p11") || prefix(cmd,P13 "wlnsh --p11")) {
        const char *args=cmd+strlen(P11 "wlnsh --p11");
        args+=strspn(args," ");
        for(int i=0;i<MODES;i++) {
            size_t n=strlen(modes[i]);
            if(prefix(args,modes[i]) && !args[n+strspn(args+n," ")]) return i;
        }
        return -1;
    }
    const char *exe=prefix(cmd,WLF "daily") ? WLF "daily":prefix(cmd,WLF "online") ? WLF "online":
                    prefix(cmd,P10 "daily") ? P10 "daily":prefix(cmd,P10 "online") ? P10 "online":
                    prefix(cmd,P9 "daily") ? P9 "daily":prefix(cmd,P9 "online") ? P9 "online":NULL;
    if(!exe) return -1;
    const char *args=cmd+strlen(exe);
    args+=strspn(args," ");
    for(int i=0;i<MODES;i++)
        if((i<6)==(strrchr(exe,'/')[1]=='d') && prefix(args,modes[i])) return i;
    return -1;
}

static int exact(const char *cmd, const char *pattern) {
    if(!prefix(cmd, pattern)) return 0;
    const char *end = cmd + strlen(pattern);
    while(*end == ' ') ++end;
    return !*end;
}
static int absent(const char *name) {
    struct stat st;
    return stat(name, &st) < 0 && errno == ENOENT;
}
int main(void) {
    session_info_t user;
    if(session_get_by_name("misa", &user) || user.uid <= 1 || user.gid <= 1) return 1;
    int listener = 0;
    unsigned listener_uuid = 0;
#ifndef WL_STATUS_HOST_TEST
    if(getuid()!=(uid_t)user.uid || getgid()!=(gid_t)user.gid) return 1;
#endif
    int responded = probe(&listener,&listener_uuid)==0;
    int n = syscall0(SYS_GET_PROCS_NUM);
    if(n <= 0 || n > 16384) return 1;
    n += 64;
    procinfo_t *ps = malloc(n * sizeof(*ps));
    if(!ps) return 1;
    int got = syscall2(SYS_GET_PROCS, n, (ewokos_addr_t)ps);
    if(got <= 0 || got >= n) return 1;
    int ssh = 0, x = 0, compositor = 0, notes = 0, calc = 0, bad = 0, guard = 0;
    int running[MODES]={0}, app_pid[MODES]={0};
    int desktop=0,desktop_pid=0,p11=0,p12=0,p13=0;
    /* Only the P13 TSX terminal supports explicit instances. Bound
     * reported PIDs to the compositor's connection limit. */
    int terminals[16],terminal_count=0;
    int inherited = 0, p10 = 0, persistent = 0, p9 = 0, p8 = 0, p7 = 0, p6 = 0, p5 = 0, p4 = 0, nsh = 0, gallery = 0, gomoku = 0, activity = 0, palette = 0;
    int native_pid = 0, notes_pid = 0, calc_pid = 0, palette_pid = 0;
    int nsh_pid = 0, gallery_pid = 0, gomoku_pid = 0, activity_pid = 0;
    unsigned native_uuid = 0;
    for(int i = 0; i < got; ++i) {
        procinfo_t *p = ps + i;
        if(p->type != TASK_TYPE_PROC || p->state == ZOMBIE || p->state == UNUSED) continue;
        p->cmd[sizeof(p->cmd)-1] = 0;
        if(prefix(p->cmd, "/sbin/sshd")) ++ssh;
        if(prefix(p->cmd, "/sbin/wl_once")) ++guard;
        if(prefix(p->cmd, "/sbin/wl_boot")) { ++guard; ++persistent; }
        if(prefix(p->cmd, "/drivers/xserverd") || !strncmp(p->cmd, "/sbin/x/", 8) ||
           prefix(p->cmd, "/bin/x/xsession")) ++x;
        int tree = version(p->cmd);
        if(!tree && !prefix(p->cmd, EW)) continue;
        if(tree>=9) {
            int index=mode_index(p->cmd);
            if(index>=0) {
                if(tree==13 && index==1 && terminal_count<16)
                    terminals[terminal_count++]=p->pid;
                if(!running[index]++) app_pid[index]=p->pid;
            }
        }
        char normalized[sizeof(p->cmd)+1];
        const char *cmd=p->cmd;
        if(tree>4) {
            const char *name=strchr(cmd+sizeof("/home/misa/")-1,'/');
            if(!name) continue;
            snprintf(normalized,sizeof(normalized),P4 "%s",name+1);
            cmd=normalized;
        }
        if(p->uid != user.uid || p->gid != user.gid) ++bad;
        if(exact(cmd, EW " gk-native") || exact(cmd, EW4 " gk-native")) {
            if(p->pid!=listener || p->uuid!=listener_uuid) { ++inherited; continue; }
            ++compositor;
            if(tree == 13) ++p13;
            else if(tree == 12) ++p12;
            else if(tree == 11) ++p11;
            else if(tree == 10) ++p10;
            else if(tree == 9) ++p9;
            else if(tree == 8) ++p8;
            else if(tree == 7) ++p7;
            else if(tree == 6) ++p6;
            else if(tree == 5) ++p5;
            else if(tree == 4) ++p4;
            native_pid = p->pid;
            native_uuid = p->uuid;
        }
        if(tree>=11 && exact(cmd,NSH " --p11 desktop")) { ++desktop; desktop_pid=p->pid; }
        if((tree>=11 && exact(cmd,NSH " --p11 notes")) || exact(cmd, EW " app notes") || exact(cmd, EW4 " app notes")) {
            ++notes;
            notes_pid = p->pid;
        }
        if((tree>=11 && exact(cmd,NSH " --p11 calc")) || exact(cmd, EW " app calc") || exact(cmd, EW4 " app calc")) {
            ++calc;
            calc_pid = p->pid;
        }
        if((tree>=11 && exact(cmd,NSH " --p11 palette")) || exact(cmd, P4 "palette")) { ++palette; palette_pid = p->pid; }
        if(exact(cmd, NSH " --gallery") || exact(cmd, NSH " /apps/nsh/res/gallery/App.tsx")) { ++gallery; gallery_pid = p->pid; }
        if(exact(cmd, NSH " --gomoku") || exact(cmd, NSH " /apps/gomoku/res/App.tsx")) { ++gomoku; gomoku_pid = p->pid; }
        if(exact(cmd, NSH " --activity") || exact(cmd, NSH " /apps/activity/res/App.tsx")) { ++activity; activity_pid = p->pid; }
        if(exact(cmd, NSH) || exact(cmd, NSH " /apps/nsh/res/App.tsx")) { ++nsh; nsh_pid = p->pid; }
    }
    free(ps);
    int consumed = absent("/etc/init0.rd");
    int retained = !consumed && persistent==1 && p10 && !absent("/etc/wl_keep");
    int ok = responded && (consumed || retained) && guard == 1 && ssh && !x && absent("/dev/x") && !bad && compositor == 1;
    int duplicate = desktop > 1 || notes > 1 || calc > 1 || nsh > 1 || gallery > 1 ||
                    gomoku > 1 || activity > 1 || palette > 1;
    for(int i=0;i<MODES;i++)
        if(running[i]>1 && !(p13 && i==1 && terminal_count==running[i])) duplicate=1;
    ok = ok && !duplicate && native_pid > 1 && native_uuid;
    printf("WL_STATUS ok=%d consumed=%d guard=%d ssh=%d x=%d native=%d wrong_user=%d notes=%d calc=%d "
           "p4=%d nsh=%d gallery=%d gomoku=%d activity=%d palette=%d duplicate=%d p5=%d probe=%d candidates=%d p6=%d p7=%d p8=%d p9=%d p10=%d p11=%d desktop=%d p12=%d p13=%d\n",
           ok, consumed, guard, ssh, x, compositor, bad, notes, calc,
           p4, nsh, gallery, gomoku, activity, palette, duplicate, p5, responded, inherited, p6, p7, p8, p9, p10, p11, desktop, p12, p13);
    if(p9 || p10 || p11 || p12 || p13) {
        printf("WL_APPS");
        for(int i=0;i<MODES;i++) printf(" %s=%d",modes[i],running[i]);
        putchar('\n');
    }
    if(ok) {
        printf("WL_PIDS native_pid=%d native_uuid=%u p4=%d p5=%d p6=%d p7=%d p8=%d p9=%d p10=%d p11=%d desktop=%d p12=%d p13=%d", native_pid, native_uuid, p4, p5, p6, p7, p8, p9, p10, p11, desktop, p12, p13);
        for(int i=0;i<MODES;i++)
            if(running[i]) printf(" %s_pid=%d",modes[i],app_pid[i]);
        for(int i=1;i<terminal_count;i++) printf(" terminal%d_pid=%d",i+1,terminals[i]);
        if(desktop) printf(" desktop_pid=%d",desktop_pid);
        if(notes) printf(" notes_pid=%d", notes_pid);
        if(calc) printf(" calc_pid=%d", calc_pid);
        if(palette) printf(" palette_pid=%d", palette_pid);
        if(nsh) printf(" nsh_pid=%d", nsh_pid);
        if(gallery) printf(" gallery_pid=%d", gallery_pid);
        if(gomoku) printf(" gomoku_pid=%d", gomoku_pid);
        if(activity) printf(" activity_pid=%d", activity_pid);
        putchar('\n');
    }
    return !ok;
}
