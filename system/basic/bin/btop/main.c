#include "btop.h"
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#ifdef __ewokos__
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#endif

enum { MIN_MS=100, MAX_MS=60000, FRAME=256*1024 };
static bt_sample sample;
static bt_view view = {.boxes=15, .ms=1000};
static volatile sig_atomic_t done;
static uint32_t folded[64];
static int folds;
static char saved_filter[sizeof(view.filter)];
static int dirty, follow, resample;
static uint32_t target_uuid;
static int target_pid;

static void stop(int sig) {
    (void)sig;
    done = 1;
}

static uint64_t now_ms(void) {
    struct timespec t = {0};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int compare(const void *left, const void *right) {
    const bt_proc *a = sample.procs + *(const int *)left;
    const bt_proc *b = sample.procs + *(const int *)right;
    int order;
    switch (view.sort) {
    case BT_SORT_NAME: order = strcmp(a->name,b->name); break;
    case BT_SORT_MEM: order = (b->mem > a->mem) - (b->mem < a->mem); break;
    case BT_SORT_PID: order = (a->pid > b->pid) - (a->pid < b->pid); break;
    default: order = (b->cpu > a->cpu) - (b->cpu < a->cpu); break;
    }
    if (!order) return (a->pid > b->pid) - (a->pid < b->pid);
    return view.reverse ? (order > 0 ? -1 : 1) : order;
}

static int lower(int c) {
    return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c;
}
static int contains(const char *s) {
    for (; *s; ++s) {
        int i = 0;
        while (view.filter[i] && lower(s[i]) == lower(view.filter[i])) ++i;
        if (!view.filter[i]) return 1;
    }
    return 0;
}
static int matches(const bt_proc *p) {
    if (!*view.filter || contains(p->name) || contains(p->cmd) || contains(p->user)) return 1;
    char id[24];
    snprintf(id,sizeof(id),"%d",p->pid);
    return contains(id);
}

static bt_proc *selected(void) {
    return view.selected >= 0 && view.selected < view.shown ?
        &sample.procs[view.order[view.selected]] : NULL;
}
static int folded_at(uint32_t uuid) {
    for (int i=0; i<folds; ++i)
        if (folded[i]==uuid) return i;
    return -1;
}

/* Iterative depth-first traversal. Children follow the current sort;
 * cycles are broken and rows without visible parents become roots. */
static void tree(int n) {
    int *items = view.depth + sample.count;
    int *parent = items + n, *stack = parent + n;
    memcpy(items,view.order,n*sizeof(int));
    for (int i=0; i<n; ++i) {
        int ppid = sample.procs[items[i]].ppid;
        parent[i] = -1;
        for (int j=0; j<n; ++j) {
            if (j != i && sample.procs[items[j]].pid == ppid) {
                parent[i] = j;
                break;
            }
        }
    }
    /* Mark visited entries even for collapsed rows, so that the second
     * pass over orphan cycles cannot redisplay a hidden subtree. */
    int out = 0;
    for (int pass=0; pass<2; ++pass) for (int i=0; i<n; ++i) {
        if (parent[i]==-2 || (!pass && parent[i]!=-1)) continue;
        int level=0, node=i, hidden=n;
        for (;;) {
            parent[node]=-2;
            if (level<hidden) {
                view.order[out]=items[node];
                view.depth[out++]=level;
                if (!*view.filter && folded_at(sample.procs[items[node]].uuid)>=0)
                    hidden=level+1;
            }
            stack[level++]=node;
            int child=-1;
            while (level) {
                for (int j=0; j<n; ++j) {
                    if (parent[j]==stack[level-1]) { child=j; break; }
                }
                if (child>=0) break;
                if (--level < hidden) hidden=n;
            }
            if (!level) break;
            node=child;
        }
    }
    view.shown=out;
}

static void rebuild(uint32_t uuid) {
    int n=0;
    for (int i=0; i<sample.count; ++i) {
        if (matches(&sample.procs[i])) view.order[n++]=i;
    }
    view.shown=n;
    if (n) {
        qsort(view.order,n,sizeof(int),compare);
        if (view.tree) tree(n);
        else memset(view.depth,0,n*sizeof(int));
    }
    if (uuid) {
        for (int i=0; i<view.shown; ++i)
            if (sample.procs[view.order[i]].uuid==uuid) { view.selected=i; return; }
        if (view.mode==BT_DETAIL) {
            view.mode=BT_NORMAL;
            strcpy(view.message,"Process exited");
        }
    }
    if (view.selected>=view.shown) view.selected=view.shown-1;
    if (view.selected<0) view.selected=0;
    if (view.offset>view.selected) view.offset=view.selected;
}

static int refresh(void) {
    bt_sample next={0};
    if (bt_collect(&next)!=0 || next.count<0 || (next.count && !next.procs)) {
        bt_free(&next);
        return -1;
    }
    int *rows=calloc(next.count ? next.count : 1,5*sizeof(int));
    if (!rows) { bt_free(&next); return -1; }
    uint32_t uuid = follow && selected() ? selected()->uuid : 0;
    free(view.order);
    bt_free(&sample);
    sample=next;
    view.order=rows;
    view.depth=rows+sample.count;
    rebuild(uuid);
    bt_record(&sample);
    return 0;
}

/* Match the desktop's user-application protections. Only ordinary CLI
 * jobs may be terminated under /bin, never session or terminal servers. */
static int user_job(const char *cmd) {
    if (!strncmp(cmd,"/bin/",5)) {
        static const char *const jobs[] = {
            "sleep","top","btop","sysinfo","svcinfo","cat","cp","find","grep",
            "bat","rg","fd","ff","fzf","vi","more","yt-dlp","curl","wget","ping"
        };
        size_t len=strcspn(cmd+5," ");
        for (unsigned i=0; i<sizeof(jobs)/sizeof(jobs[0]); ++i)
            if (strlen(jobs[i])==len && !strncmp(cmd+5,jobs[i],len)) return 1;
        return 0;
    }
    return !strncmp(cmd,"/apps/",6) && strncmp(cmd,"/apps/xapps/",12) &&
        strncmp(cmd,"/apps/activity/",15) && strncmp(cmd,"/apps/xfinder/",14) &&
        strncmp(cmd,"/apps/ewwayd/",13) && !strstr(cmd,"/apps/activity/res/App.tsx") &&
        !strstr(cmd," --activity") && !strstr(cmd," --p11 desktop") &&
        !strstr(cmd," --resident") && !strstr(cmd," --p11 terminal");
}

static int allowed(int pid, uint32_t uuid) {
    int uid=getuid();
    if (uid<=0 || pid<=1 || !uuid) return 0;
    procinfo_t p;
    int ancestor=getpid();
    for (int i=0; ancestor>1; ++i) {
        if (ancestor==pid || i==128 || proc_info(ancestor,&p)) return 0;
        ancestor=p.father_pid;
    }
    return !proc_info(pid,&p) && p.pid==pid && p.uid==uid && p.uuid==uuid &&
        p.type==TASK_TYPE_PROC && p.state>CREATED && p.state<ZOMBIE &&
        user_job(p.cmd) && proc_check_uuid(pid,uuid);
}

enum { UP=256, DOWN, LEFT, RIGHT, PGUP, PGDN, HOME_KEY, END_KEY, DEL, IGNORE };

static void key(int k) {
    if (k==IGNORE) return;
    dirty=1;
    *view.message=0;
    if (k==3 || k==4) { done=1; return; }
    if (view.mode==BT_KILL) {
        view.mode=BT_NORMAL;
        if (k=='y' || k=='Y') {
            if (!allowed(target_pid,target_uuid))
                strcpy(view.message,"Process gone or protected");
            else if (kill(target_pid,SIGKILL)!=0)
                strcpy(view.message,"Signal failed");
            else {
                klog("BTOP_KILL pid=%d\n",target_pid);
                strcpy(view.message,"Signal sent");
                resample=1;
            }
        }
        return;
    }
    if (view.mode==BT_FILTER) {
        size_t len=strlen(view.filter);
        if (k==27) {
            strcpy(view.filter,saved_filter);
            view.mode=BT_NORMAL;
        } else if (k=='\r' || k=='\n') view.mode=BT_NORMAL;
        else if (k==21 || k==DEL) *view.filter=0;
        else if (k==8 || k==127) {
            if (len) view.filter[len-1]=0;
        } else if (k>=32 && k<127 && len+1<sizeof(view.filter)) {
            view.filter[len]=k;
            view.filter[len+1]=0;
        }
        view.selected=view.offset=follow=0;
        rebuild(0);
        return;
    }
    if (view.mode==BT_HELP) { view.mode=BT_NORMAL; return; }
    if (k=='q' || k=='Q') { done=1; return; }
    if (k==27 || k=='m') { view.mode=view.mode==BT_NORMAL ? BT_MENU : BT_NORMAL; return; }
    if (k=='h' || k=='?') { view.mode=BT_HELP; return; }
    if (k=='\r' || k=='\n') {
        if (view.mode!=BT_NORMAL) view.mode=BT_NORMAL;
        else if (selected() && (view.boxes & BT_PROC)) { view.mode=BT_DETAIL; follow=1; }
        return;
    }

    if (k=='<') k=LEFT;
    if (k=='>') k=RIGHT;
    bt_proc *p=selected();
    uint32_t uuid=p ? p->uuid : 0;
    int page=view.rows>8 ? view.rows/2 : 4;
    switch (k) {
    case '1': case '2': case '3': case '4': {
        int boxes=view.boxes^(1<<(k-'1'));
        if (boxes) view.boxes=boxes;
        if (!(view.boxes & BT_PROC) && view.mode==BT_DETAIL) view.mode=BT_NORMAL;
        break;
    }
    case 'p':
        view.boxes=view.boxes==15 ? 9 : view.boxes==9 ? 8 : 15;
        break;
    case '+': case '=': if (view.ms<MAX_MS) view.ms+=100; break;
    case '-': if (view.ms>MIN_MS) view.ms-=100; break;
    case ' ':
        if (view.tree && (view.boxes & BT_PROC) && p) {
            int i=folded_at(uuid);
            if (*view.filter) strcpy(view.message,"Clear filter before folding");
            else if (i>=0) folded[i]=folded[--folds];
            else if (folds<64) folded[folds++]=uuid;
            else strcpy(view.message,"Fold limit reached");
            rebuild(uuid);
            break;
        }
        /* fall through */
    case 'u':
        view.paused=!view.paused;
        if (!view.paused) resample=1;
        break;
    case 'f': case '/':
        view.boxes|=BT_PROC;
        strcpy(saved_filter,view.filter);
        view.mode=BT_FILTER;
        break;
    case DEL:
        *view.filter=0;
        rebuild(uuid);
        break;
    case RIGHT: case LEFT: case 'r': case 'e':
        if (k=='r') view.reverse=!view.reverse;
        else if (k=='e') view.tree=!view.tree;
        else view.sort=(view.sort+(k==RIGHT?1:3))%4;
        if (!follow) view.selected=view.offset=0;
        rebuild(follow?uuid:0);
        break;
    case UP: case DOWN: case PGUP: case PGDN: case HOME_KEY: case END_KEY:
        if (!(view.boxes&BT_PROC) || !p) break;
        if (k==HOME_KEY) view.selected=0;
        else if (k==END_KEY) view.selected=view.shown-1;
        else view.selected+=(k==UP?-1:k==DOWN?1:k==PGUP?-page:page);
        if (view.selected<0) view.selected=0;
        if (view.selected>=view.shown) view.selected=view.shown-1;
        follow=1;
        break;
    case 'k': case 't':
        if (!(view.boxes&BT_PROC) || view.mode==BT_MENU || !p) break;
        if (view.rows<10 || view.cols<54) break;
        if (allowed(p->pid,p->uuid)) {
            target_pid=p->pid;
            target_uuid=p->uuid;
            view.mode=BT_KILL;
        } else {
            view.mode=BT_NORMAL;
            strcpy(view.message,"Protected process");
        }
        break;
    }
    if (view.ms<MIN_MS) view.ms=MIN_MS;
    if (view.ms>MAX_MS) view.ms=MAX_MS;
}

static int escape_key(const char *s) {
    if (!strcmp(s,"OP") || !strcmp(s,"[11~")) return 'h';
    if (!strcmp(s,"[1~")) return HOME_KEY;
    if (!strcmp(s,"[4~")) return END_KEY;
    if (!strcmp(s,"[5~")) return PGUP;
    if (!strcmp(s,"[6~")) return PGDN;
    if (!strcmp(s,"[3~")) return DEL;
    if ((s[0]=='O' || s[0]=='[') && !s[2]) {
        switch (s[1]) {
        case 'A': return UP;
        case 'B': return DOWN;
        case 'C': return RIGHT;
        case 'D': return LEFT;
        case 'H': return HOME_KEY;
        case 'F': return END_KEY;
        }
    }
    return IGNORE;
}

static int send_all(const char *data, int len) {
    while (len>0) {
        int n=write(1,data,len>4096?4096:len);
        if (n>0) { data+=n; len-=n; }
        else if (n<0 && errno==EINTR) continue;
        else if (n<0 && errno==EAGAIN && !done) usleep(1000);
        else return -1;
    }
    return 0;
}
static int resized(void) {
    struct winsize ws={0};
    if (ioctl(0,TIOCGWINSZ,&ws) || !ws.ws_col || !ws.ws_row) return 0;
    if (view.cols==ws.ws_col && view.rows==ws.ws_row) return 0;
    if (view.mode==BT_KILL) view.mode=BT_NORMAL;
    view.cols=ws.ws_col;
    view.rows=ws.ws_row;
    return 1;
}

static int interact(char *frame) {
    char seq[24]={0};
    int esc=0, ready=0;
    uint64_t due=0, esc_due=0;
    view.cols=80;
    view.rows=24;
    while (!done) {
        uint64_t now=now_ms();
        if (esc && now>=esc_due) {
            if (esc==1) key(27);
            esc=0;
        }
        int frozen=view.paused || view.mode==BT_KILL;
        if (!frozen && (now>=due || resample)) {
            if (refresh()) return 1;
            dirty=1;
            due=now+view.ms;
            resample=0;
        }
        if (resized() || dirty) {
            int n=bt_draw(frame,FRAME,&sample,&view);
            if (n<1 || n>FRAME || send_all(frame,n)) return 1;
            if (!ready) {
                klog("BTOP_READY rows=%d cols=%d cores=%d count=%d\n",
                     view.rows,view.cols,sample.cores,sample.count);
                ready=1;
            }
            dirty=0;
        }
        now=now_ms();
        int wait=200;
        if (!frozen && due<=now) wait=0;
        else if (!frozen && due-now<(uint64_t)wait) wait=due-now;
        if (esc && esc_due<=now) wait=0;
        else if (esc && esc_due-now<(uint64_t)wait) wait=esc_due-now;
        struct pollfd fd={.fd=0,.events=POLLIN};
        int rc=poll(&fd,1,wait);
        if (rc<0 && errno==EINTR) continue;
        if (rc<0 || (fd.revents & (POLLHUP|POLLERR|POLLNVAL))) break;
        if (!(fd.revents&POLLIN)) continue;
        unsigned char data[128];
        int len=read(0,data,sizeof(data));
        if (len<0 && (errno==EAGAIN || errno==EINTR)) continue;
        if (len<=0) break;
        int ms=view.ms;
        for (int i=0; i<len && !done; ++i) {
            unsigned char c=data[i];
            if (c==27) { esc=1; esc_due=now_ms()+60; continue; }
            if (esc) {
                if (esc==1 && c!='[' && c!='O') { esc=0; continue; }
                if (esc>=(int)sizeof(seq)) { esc=0; continue; }
                seq[esc-1]=c;
                seq[esc]=0;
                ++esc;
                if (esc>=3 && c>=64 && c<=126) {
                    key(escape_key(seq));
                    esc=0;
                }
            } else key(c);
            /* Do not accept a pasted confirmation in the same read. */
            if (view.mode==BT_KILL) break;
        }
        if (view.ms!=ms) due=now_ms()+view.ms;
    }
    return 0;
}

static int terminal(void) {
    static const char enter[]="\033[?1049h\033[?25l\033[0m\033[H\033[2J";
    static const char leave[]="\033[0m\033[?25h\033[?1049l\033[?25h";
    struct termios saved;
    if (!isatty(1) || tcgetattr(0,&saved)) {
        fputs("btop: interactive terminal required; try --once\n",stderr);
        return 1;
    }
    char *frame=malloc(FRAME);
    if (!frame) return 1;
    struct termios raw=saved;
    cfmakeraw(&raw);
    signal(SIGINT,stop);
    signal(SIGTERM,stop);
    int rc=1;
    if (!tcsetattr(0,TCSANOW,&raw)) {
        if (!send_all(enter,sizeof(enter)-1)) rc=interact(frame);
        send_all(leave,sizeof(leave)-1);
        tcsetattr(0,TCSANOW,&saved);
        klog("BTOP_EXIT status=%d\n",rc);
    }
    free(frame);
    return rc;
}

static int once(void) {
    if (refresh()) return 1;
    usleep(100000);
    if (refresh()) return 1;
    printf("CPU %u.%u%% (%d cores)  Uptime %us\n",sample.cpu/10,sample.cpu%10,
           sample.cores,sample.uptime);
    printf("Memory %llu / %llu KiB\n",(unsigned long long)(sample.used/1024),
           (unsigned long long)(sample.total/1024));
    if (sample.disk_ok) printf("Disk read %llu B/s write %llu B/s\n",
        (unsigned long long)sample.rd,(unsigned long long)sample.wr);
    else puts("Disk unavailable");
    if (sample.net_ok) printf("Network receive %llu B/s send %llu B/s\n",
        (unsigned long long)sample.rx,(unsigned long long)sample.tx);
    else puts("Network unavailable");
    puts("PID  PPID  USER  CPU%  MEM(KiB)  STATE  PROCESS");
    for (int i=0; i<view.shown; ++i) {
        const bt_proc *p=sample.procs+view.order[i];
        printf("%d  %d  %s  %u.%u  %llu  %s  %s\n",p->pid,p->ppid,p->user,
               p->cpu/10,p->cpu%10,(unsigned long long)(p->mem/1024),p->state,p->name);
    }
    return 0;
}

static void usage(FILE *out) {
    fputs("Usage: btop [--once] [-u|--update MS] [-f|--filter TEXT]\n"
          "  --once        plain snapshot for scripts\n"
          "  --update MS   refresh interval 100..60000 ms (default 1000)\n"
          "  --filter TEXT match process, user or PID\n"
          "  -h, --help    show usage     -V, --version    show version\n"
          "Keys: h help, m menu, 1-4 panels, u pause, f filter, q quit\n",out);
}

int main(int argc, char **argv) {
    int plain=0;
    for (int i=1; i<argc; ++i) {
        const char *arg=argv[i];
        if (!strcmp(arg,"--once")) plain=1;
        else if (!strcmp(arg,"--version") || !strcmp(arg,"-v") || !strcmp(arg,"-V")) {
            puts("btop (EwokOS compatible) 1.0");
            return 0;
        } else if (!strcmp(arg,"--help") || !strcmp(arg,"-h")) {
            usage(stdout);
            return 0;
        } else if (!strcmp(arg,"--update") || !strcmp(arg,"-u")) {
            if (++i>=argc) goto invalid;
            char *end;
            long ms=strtol(argv[i],&end,10);
            if (*end || ms<MIN_MS || ms>MAX_MS) goto invalid;
            view.ms=ms;
        } else if (!strcmp(arg,"--filter") || !strcmp(arg,"-f")) {
            if (++i>=argc || strlen(argv[i])>=sizeof(view.filter)) goto invalid;
            for (const unsigned char *p=(unsigned char *)argv[i]; *p; ++p)
                if (*p<32 || *p>126) goto invalid;
            strcpy(view.filter,argv[i]);
        } else goto invalid;
    }
    int rc=plain?once():terminal();
    free(view.order);
    bt_free(&sample);
    if (rc) fputs("btop: unable to display system data\n",stderr);
    return rc;
invalid:
    usage(stderr);
    return 2;
}
