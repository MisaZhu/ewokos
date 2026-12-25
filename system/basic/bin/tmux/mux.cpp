// EwokOS tmux-compatible pane manager. PTY slots are stable across rearrangements.
#include "mux.h"
#include "pane_pty.h"
#include "../../../xwin/apps/foot/FootGrid.h"
#include <new>

namespace {
using Grid = Ewok::FootGrid;
constexpr int Slots = 16;
struct Rect { int x, y, w, h; };
struct Window;
struct Node {
    Window *win;
    Node *parent, *a, *b;
    Grid *grid;
    Rect r;
    bool horizontal;
    int ratio; // first child's share in thousandths
};
struct Window {
    Node *root, *focus, *last;
    bool zoom, compact;
    int layout;
    char title[48];
};
enum Mode { Normal, Prefix, Help, Choose, KillPane, KillWindow, Rename, Command, Copy, Numbers };
struct State {
    Node nodes[2*Slots-1]; // leaves first, followed by internal split nodes
    Window wins[Slots], *win, *previous;
    int rows, cols, choice, cx, cy, anchorX, anchorY;
    Mode mode;
    bool dirty, detach, selecting;
    const char *message;
    char session[48], prompt[128], escape[24], *paste;
    int length, escaped, pasted;
} s;

int bound(int v, int lo, int hi) { return v<lo ? lo : v>hi ? hi : v; }
int slot(Node *n) { return n-s.nodes; }
int indexOf(Window *w) { return w-s.wins; }

// Never let a name supplied by a client inject terminal controls.
void label(char *dst, const char *src) {
    int i=0;
    for (; src && src[i] && i<47; ++i)
        dst[i]=(unsigned char)src[i]>=32 && src[i]!=127 ? src[i] : '_';
    dst[i]=0;
}
int leaves(Node *n, Node **out) {
    if (n->grid) { out[0]=n; return 1; }
    int k=leaves(n->a,out);
    return k+leaves(n->b,out+k);
}
int ordinal(Node **list, int count, Node *n) {
    for (int i=0;i<count;i++) if (list[i]==n) return i;
    return 0;
}
int minimum(Node *n, bool horizontal) {
    if (n->grid) return 1;
    int a=minimum(n->a,horizontal), b=minimum(n->b,horizontal);
    return n->horizontal==horizontal ? a+1+b : (a>b?a:b);
}
bool arrange(Node *n, Rect r) {
    n->r=r;
    if (n->grid) {
        if (n->grid->cols()==r.w && n->grid->rows()==r.h) return true;
        return n->grid->resize(r.h,r.w) && pane_resize(slot(n),r.h,r.w)==0;
    }
    bool h=n->horizontal;
    int total=(h?r.w:r.h)-1;
    int a=bound((total*n->ratio+500)/1000,minimum(n->a,h),total-minimum(n->b,h));
    Rect first=r, second=r;
    if (h) { first.w=a; second.w=total-a; second.x+=a+1; }
    else { first.h=a; second.h=total-a; second.y+=a+1; }
    bool ok=arrange(n->a,first);
    return arrange(n->b,second) && ok;
}
Node *visible(Window *w) { return w->zoom || w->compact ? w->focus : w->root; }
bool layout(Window *w) {
    w->compact=minimum(w->root,true)>s.cols || minimum(w->root,false)>=s.rows;
    return arrange(visible(w),{0,0,s.cols,s.rows-1});
}
void activate(Window *w) {
    if (w!=s.win && w && w->root) {
        s.previous=s.win;
        s.win=w;
    }
}
void focus(Node *n) {
    Window *w=n->win;
    if (w->focus!=n) {
        w->last=w->focus;
        w->focus=n;
        if (w->zoom || w->compact) { w->zoom=false; layout(w); }
    }
}
Node *openPane(Window *w, int rows, int cols) {
    for (int i=0;i<Slots;i++) {
        Node *n=s.nodes+i;
        if (n->win) continue;
        void *mem=malloc(sizeof(Grid));
        if (!mem) break;
        Grid *grid=new(mem) Grid;
        if (!grid->resize(rows,cols) || pane_open(i,rows,cols)!=0) {
            grid->~Grid();
            free(mem);
            break;
        }
        n->grid=grid;
        n->win=w;
        return n;
    }
    s.message="Cannot open pane (limit 16)";
    return nullptr;
}
void release(Node *n) {
    pane_close(slot(n));
    n->grid->~Grid();
    free(n->grid);
    *n={};
}
void newWindow(const char *title="sh") {
    for (auto &w:s.wins) if (!w.root) {
        Node *n=openPane(&w,s.rows-1,s.cols);
        if (!n) return;
        w.root=w.focus=n;
        label(w.title,title);
        layout(&w);
        activate(&w);
        return;
    }
    s.message="Window limit reached";
}
Window *next(Window *w, int step) {
    for (int i=1;i<=Slots;i++) {
        Window *other=s.wins+(indexOf(w)+step*i+Slots)%Slots;
        if (other->root) return other;
    }
    return nullptr;
}
Node *join(Node *a, Node *b, bool horizontal, int ratio) {
    for (int i=Slots;i<2*Slots-1;i++) {
        Node *n=s.nodes+i;
        if (n->win) continue;
        n->win=a->win;
        n->a=a; n->b=b;
        a->parent=b->parent=n;
        n->horizontal=horizontal;
        n->ratio=ratio;
        return n;
    }
    return nullptr; // A binary tree with N leaves uses at most N-1 branches.
}
void replace(Window *w, Node *parent, Node *old, Node *n) {
    if (!parent) w->root=n;
    else if (parent->a==old) parent->a=n;
    else parent->b=n;
    n->parent=parent;
}
void split(bool horizontal) {
    Window *w=s.win;
    if (w->zoom) { w->zoom=false; layout(w); }
    Node *a=w->focus, *parent=a->parent;
    Rect r=a->r;
    if (w->compact || (horizontal?r.w:r.h)<3) { s.message="Pane too small"; return; }
    Node *b=openPane(w,horizontal?r.h:(r.h-1)/2,horizontal?(r.w-1)/2:r.w);
    if (!b) return;
    replace(w,parent,a,join(a,b,horizontal,500));
    focus(b);
    layout(w);
}
void leaveMode() {
    if (s.mode==Copy && s.win) {
        Grid *g=s.win->focus->grid;
        g->scroll(-g->history());
        g->deselect();
    }
    s.mode=Normal;
    s.escaped=s.length=0;
    s.selecting=false;
}
void closePane(Node *n) {
    Window *w=n->win;
    if (s.win==w) leaveMode();
    if (Node *parent=n->parent) {
        Node *other=parent->a==n ? parent->b : parent->a;
        replace(w,parent->parent,parent,other);
        *parent={};
        if (w->focus==n) {
            while (!other->grid) other=other->a;
            w->focus=w->last?w->last:other;
            w->last=nullptr;
        }
        if (w->last==n) w->last=nullptr;
        w->zoom=false;
        layout(w);
    } else {
        *w={};
        if (s.win==w) s.win=s.previous?s.previous:next(w,1);
        if (s.previous==w || s.previous==s.win) s.previous=nullptr;
    }
    release(n);
}

// Redistribute the same leaves, preserving each PTY, grid and focus.
Node *balance(Node **list, int count, int layoutId) {
    if (count==1) return list[0];
    int k=count/2;
    Node *a=balance(list,k,layoutId==2?3:layoutId==3?2:layoutId);
    Node *b=balance(list+k,count-k,layoutId==2?3:layoutId==3?2:layoutId);
    return join(a,b,layoutId==0 || layoutId==2,1000*k/count);
}
void cycleLayout() {
    Window *w=s.win;
    Node *list[Slots];
    int count=leaves(w->root,list);
    for (int i=Slots;i<2*Slots-1;i++) if (s.nodes[i].win==w) s.nodes[i]={};
    w->zoom=false;
    w->root=balance(list,count,w->layout);
    w->layout=(w->layout+1)%3;
    layout(w);
}
void arrow(char key, int adjust) {
    Window *w=s.win;
    Node *n=w->focus;
    bool h=key=='C'||key=='D', forward=key=='B'||key=='C';
    for (Node *p=n->parent;p;n=p,p=n->parent) {
        if (p->horizontal!=h) continue;
        if (adjust) {
            int size=(h?p->r.w:p->r.h)-1;
            if (w->zoom || w->compact || size<=1) return;
            int a=(h?p->a->r.w:p->a->r.h)+(forward?adjust:-adjust);
            p->ratio=bound((1000*a+size/2)/size,1,999);
            layout(w);
            return;
        }
        if ((p->a==n)!=forward) continue;
        Node *target=forward?p->b:p->a;
        Rect r=w->focus->r;
        while (!target->grid) {
            Rect b=target->b->r;
            bool second=target->horizontal==h ? !forward :
                (h ? r.y+r.h/2>=b.y : r.x+r.w/2>=b.x);
            target=second?target->b:target->a;
        }
        focus(target);
        return;
    }
}

void send(const char *data, int len) {
    while (len>0) {
        int chunk=len>PANE_WRITE_MAX?PANE_WRITE_MAX:len;
        if (pane_write(slot(s.win->focus),data,chunk)!=0) {
            s.message="Pane input failed";
            break;
        }
        data+=chunk;
        len-=chunk;
    }
}
void selectWindow(int i) {
    if (i>=0 && i<Slots && s.wins[i].root) activate(s.wins+i);
    else s.message="No such window";
}
void killWindow() {
    Node *list[Slots];
    int n=leaves(s.win->root,list);
    for (int i=0;i<n;i++) closePane(list[i]);
}
void prefix(char key) {
    Window *w=s.win;
    Node *list[Slots];
    int count=leaves(w->root,list), current=ordinal(list,count,w->focus);
    Grid *g=w->focus->grid;
    s.mode=Normal;
    if (key>='0' && key<='9') { selectWindow(key-'0'); return; }
    switch (key) {
    case 2: send(&key,1); break;
    case '%': split(true); break;
    case '"': split(false); break;
    case ' ': cycleLayout(); break;
    case 'o': focus(list[(current+1)%count]); break;
    case ';': if (w->last) focus(w->last); break;
    case 'z': w->zoom=!w->zoom; layout(w); break;
    case 'c': newWindow(); break;
    case 'n': activate(next(w,1)); break;
    case 'p': activate(next(w,-1)); break;
    case 'l': activate(s.previous); break;
    case 'x': s.mode=KillPane; break;
    case '&': s.mode=KillWindow; break;
    case ',': s.mode=Rename; break;
    case ':': s.mode=Command; break;
    case 'w': s.mode=Choose; s.choice=indexOf(w); break;
    case 'q': s.mode=Numbers; break;
    case '?': s.mode=Help; break;
    case 'd': s.detach=true; break;
    case '[': s.mode=Copy; s.cx=g->x(); s.cy=g->y(); break;
    case ']':
        if (s.pasted) {
            if (g->bracketed()) send("\033[200~",6);
            send(s.paste,s.pasted);
            if (g->bracketed()) send("\033[201~",6);
        } else s.message="No buffer";
        break;
    }
}
void command(char *line) {
    char *arg=strchr(line,' ');
    if (arg) { *arg++=0; while (*arg==' ') ++arg; }
    else arg=line+strlen(line);
    if (!strcmp(line,"new-window") || !strcmp(line,"neww"))
        newWindow(!strncmp(arg,"-n ",3)?arg+3:"sh");
    else if (!strcmp(line,"split-window") || !strcmp(line,"splitw")) split(!strcmp(arg,"-h"));
    else if (!strcmp(line,"rename-window") || !strcmp(line,"renamew")) label(s.win->title,arg);
    else if (!strcmp(line,"select-window") || !strcmp(line,"selectw")) {
        if (!strncmp(arg,"-t ",3)) arg+=3;
        selectWindow(*arg>='0' && *arg<='9'?atoi(arg):-1);
    }
    else if (!strcmp(line,"next-window") || !strcmp(line,"next")) prefix('n');
    else if (!strcmp(line,"previous-window") || !strcmp(line,"prev")) prefix('p');
    else if (!strcmp(line,"list-windows") || !strcmp(line,"lsw")) prefix('w');
    else if (!strcmp(line,"kill-pane") || !strcmp(line,"killp")) closePane(s.win->focus);
    else if (!strcmp(line,"kill-window") || !strcmp(line,"killw")) killWindow();
    else if (!strcmp(line,"next-layout")) cycleLayout();
    else if (!strcmp(line,"copy-mode")) prefix('[');
    else if (!strcmp(line,"paste-buffer")) prefix(']');
    else if (!strcmp(line,"list-keys") || !strcmp(line,"lsk")) prefix('?');
    else if (!strcmp(line,"detach-client") || !strcmp(line,"detach")) prefix('d');
    else if (!strcmp(line,"send-keys")) send(arg,strlen(arg));
    else s.message="Unknown command";
}
void edit(char c) {
    if (c=='\r' || c=='\n') {
        bool rename=s.mode==Rename;
        s.prompt[s.length]=0;
        leaveMode();
        if (*s.prompt) {
            if (rename) label(s.win->title,s.prompt);
            else command(s.prompt);
        }
    } else if (c==127 || c==8) {
        if (s.length) {
            do { --s.length; } while (s.length && (s.prompt[s.length]&0xc0)==0x80);
        }
    } else if (c==21) s.length=0;
    else if ((unsigned char)c>=32 && s.length<(int)sizeof(s.prompt)-1) s.prompt[s.length++]=c;
    s.prompt[s.length]=0;
}
void copyKey(char c) {
    Grid *g=s.win->focus->grid;
    switch (c) {
    case 'q': leaveMode(); return;
    case 'h': --s.cx; break;
    case 'l': ++s.cx; break;
    case 'j': ++s.cy; break;
    case 'k': --s.cy; break;
    case 'b': g->scroll(g->rows()-1); break;
    case 'f': case 22: g->scroll(1-g->rows()); break;
    case 'g': g->scroll(g->history()); s.cy=0; break;
    case 'G': g->scroll(-g->history()); s.cy=g->rows()-1; break;
    case '0': case 1: s.cx=0; break;
    case '$': case 5: s.cx=g->cols()-1; break;
    case ' ': case 0: s.anchorX=s.cx; s.anchorY=s.cy-g->offset(); s.selecting=true; break;
    case 'y': case '\n': case '\r': case 23: {
        if (!s.selecting) g->select(0,s.cy,g->cols()-1,s.cy);
        char *buf=(char*)malloc(g->rows()*(8*g->cols()+1)+1);
        if (buf) {
            free(s.paste); s.paste=buf;
            s.pasted=g->copy(buf);
            s.message="Copied to buffer";
        } else s.message="Buffer allocation failed";
        leaveMode();
        return;
    }
    }
    if (s.cy<0) g->scroll(1);
    if (s.cy>=g->rows()) g->scroll(-1);
    s.cx=bound(s.cx,0,g->cols()-1);
    s.cy=bound(s.cy,0,g->rows()-1);
    if (s.selecting) g->select(s.anchorX,s.anchorY+g->offset(),s.cx,s.cy);
}
void special(char c) {
    bool direction=c>='A' && c<='D';
    if (s.mode==Prefix) {
        leaveMode();
        if (direction) arrow(c,strstr(s.escape,";5")?1:strstr(s.escape,";3")?5:0);
        else if (!strcmp(s.escape,"\033[5~")) { prefix('['); copyKey('b'); }
    } else if (s.mode==Choose && direction) {
        s.choice=indexOf(next(s.wins+s.choice,c=='A'?-1:1));
    } else if (s.mode==Copy) {
        if (direction) copyKey("kjlh"[c-'A']);
        else if (!strcmp(s.escape,"\033[5~")) copyKey('b');
        else if (!strcmp(s.escape,"\033[6~")) copyKey('f');
        else if (c=='H' || c=='F') copyKey(c=='H'?'0':'$');
    }
}
void input(char c) {
    if (c==3 || c==7) { leaveMode(); return; }
    if (s.escaped || c==27) {
        if (s.escaped && c==27) { leaveMode(); return; }
        s.escape[s.escaped++]=c;
        if (s.escaped==2 && c!='[' && c!='O') { leaveMode(); return; }
        if (s.escaped>=3 && c>=64 && c<=126) {
            s.escape[s.escaped]=0;
            s.escaped=0;
            special(c);
        } else if (s.escaped==(int)sizeof(s.escape)-1) leaveMode();
        return;
    }
    switch (s.mode) {
    case Prefix: prefix(c); break;
    case KillPane: case KillWindow: {
        bool window=s.mode==KillWindow;
        leaveMode();
        if (c=='y' || c=='Y') {
            if (window) killWindow();
            else closePane(s.win->focus);
        }
        break;
    }
    case Rename: case Command: edit(c); break;
    case Copy: copyKey(c); break;
    case Choose:
        if (c=='j' || c=='k') s.choice=indexOf(next(s.wins+s.choice,c=='j'?1:-1));
        else {
            leaveMode();
            if (c=='\r'||c=='\n') selectWindow(s.choice);
            else if (c>='0' && c<='9') selectWindow(c-'0');
        }
        break;
    case Numbers:
        if (c>='0' && c<='9') {
            Node *list[Slots];
            if (c-'0'<leaves(s.win->root,list)) focus(list[c-'0']);
        }
        leaveMode();
        break;
    default: leaveMode(); break;
    }
}

// Build one complete frame in the server buffer. Coalesce adjacent runs,
// including CJK cells that the Foot painter emits one glyph at a time.
struct Frame {
    char *buf;
    int cap, used;
    bool plain;
    void put(char c) { if (used<cap) buf[used++]=c; else used=cap+1; }
    void text(const char *str) { while (*str) put(*str++); }
    void num(int v) {
        if (v>=10) num(v/10);
        put('0'+v%10);
    }
    void move(int x, int y) { text("\033["); num(y+1); put(';'); num(x+1); put('H'); }
    void color(uint32_t rgb) {
        num((rgb>>16)&255); put(';'); num((rgb>>8)&255); put(';'); num(rgb&255);
    }
    void style(Grid::Ink ink) {
        text("\033[0");
        if (ink.flags&Grid::Bold) text(";1");
        if (ink.flags&Grid::Underline) text(";4");
        if (ink.flags&(Grid::Inverse|Grid::Selected)) text(";7");
        if (ink.fg) { text(";38;2;"); color(ink.fg); }
        if (ink.bg) { text(";48;2;"); color(ink.bg); }
        put('m');
    }
    void pane(Node *n) {
        Rect r=n->r;
        if (!n->grid) {
            Rect b=n->b->r;
            text("\033[0;38;2;0;205;0m");
            if (n->horizontal) {
                for (int i=0;i<r.h;i++) { move(b.x-1,r.y+i); text("│"); }
            } else {
                move(r.x,b.y-1);
                for (int i=0;i<r.w;i++) text("─");
            }
            pane(n->a);
            pane(n->b);
            return;
        }
        int x=-1,y=-1;
        Grid::Ink old{};
        text("\033[0m");
        n->grid->paint([&](int row, int col, int width, const char *run, Grid::Ink ink) {
            if (row>=r.h || col+width>r.w) return true;
            if (row!=y || col!=x) move(r.x+col,r.y+row);
            x=col+width; y=row;
            ink.flags&=~Grid::Wide;
            if (!plain && (ink.fg!=old.fg || ink.bg!=old.bg || ink.flags!=old.flags)) {
                style(ink);
                old=ink;
            }
            text(run);
            return used<=cap;
        });
    }
    void clipped(const char *str, int available) {
        for (; *str && available>0; ++str) {
            unsigned char c=*str;
            if (c>=128) {
                int len=c>=240?4:c>=224?3:2;
                if (c<194 || c>244 || available<2) return;
                for (int i=1;i<len;i++) if ((str[i]&192)!=128) return;
                for (int i=0;i<len;i++) put(str[i]);
                str+=len-1;
                available-=2; // conservative width for UTF-8 labels
            } else { put(*str); --available; }
        }
    }
    void window(Window *w) {
        num(indexOf(w)); put(':'); text(w->title);
        if (w==s.win) put('*');
        else if (w==s.previous) put('-');
        if (w->zoom) put('Z');
    }
    void bar() {
        move(0,s.rows-1);
        text("\033[0;30;48;2;0;205;0m\033[2K");
        if (s.message) clipped(s.message,s.cols);
        else switch (s.mode) {
        case KillPane: clipped("kill-pane? (y/n)",s.cols); break;
        case KillWindow: clipped("kill-window? (y/n)",s.cols); break;
        case Rename: case Command: {
            const char *lead=s.mode==Rename?"(rename-window) ":":";
            clipped(lead,s.cols);
            clipped(s.prompt,s.cols-(int)strlen(lead));
            break;
        }
        case Copy:
            if (s.cols>=18) {
                text("Copy ["); num(s.win->focus->grid->offset()); put('/');
                num(s.win->focus->grid->history()); put(']');
            }
            break;
        case Help: clipped("Key bindings   q: return",s.cols); break;
        case Choose: clipped("Select window   Enter: choose  q: return",s.cols); break;
        case Numbers: clipped("Select pane by number",s.cols); break;
        default: {
            char line[1024];
            Frame f{line,(int)sizeof(line),0,false};
            if (s.mode==Prefix) f.text("C-b ");
            f.put('['); f.text(s.session); f.text("] ");
            for (auto &w:s.wins) if (w.root) {
                f.window(&w); f.put(' ');
            }
            line[f.used]=0;
            clipped(line,s.cols);
            break;
        }
        }
        text("\033[0m");
    }
    void draw() {
        text("\033[?25l\033[0m\033[H\033[2J");
        Node *n=s.win->focus;
        if (s.mode==Help) {
            const char *lines[]={
                "tmux   Press Ctrl+b, release, then a key",
                "% / \"       Split left-right / top-bottom",
                "Arrows / o  Select adjacent / next pane",
                "C-Arrows    Resize pane (Alt for 5 cells)",
                "z / Space   Zoom / cycle layouts",
                "q / ; / x   Numbers / last pane / kill pane",
                "c / , / &   New / rename / kill window",
                "n / p / l   Next / previous / last window",
                "0-9 / w     Select window / window list",
                "[ / ]       Copy mode / paste",
                "In copy mode: arrows, PgUp/PgDn, g/G",
                "Space begins selection, Enter copies, q exits",
                ": / d       Command prompt / detach",
                "Ctrl+b      Send literal Ctrl+b"
            };
            int y=0;
            for (auto line:lines) {
                if (y>=s.rows-1) break;
                move(0,y++); clipped(line,s.cols);
            }
        } else if (s.mode==Choose) {
            int y=0;
            for (auto &w:s.wins) if (w.root && y<s.rows-1) {
                move(0,y++);
                if (s.choice==indexOf(&w)) text("\033[7m");
                char line[64];
                Frame f{line,(int)sizeof(line),0,false};
                f.window(&w);
                line[f.used]=0;
                clipped(line,s.cols);
                text("\033[0m");
            }
        } else {
            pane(visible(s.win));
            if (s.mode==Numbers) {
                Node *list[Slots];
                int count=leaves(s.win->root,list);
                for (int i=0;i<count;i++) {
                    if (visible(s.win)==n && list[i]!=n) continue;
                    Rect r=list[i]->r;
                    move(r.x+(r.w-1)/2,r.y+r.h/2);
                    text("\033[0;7m"); num(i);
                }
            }
        }
        bar();
        if (s.mode==Copy || ((s.mode==Normal || s.mode==Prefix) && n->grid->cursor())) {
            move(n->r.x+(s.mode==Copy?s.cx:n->grid->x()),
                 n->r.y+(s.mode==Copy?s.cy:n->grid->y()));
            text("\033[?25h");
        }
    }
};
bool dimensions(int rows,int cols) {
    return rows>=2 && rows<=Grid::MaxRows && cols>=1 && cols<=Grid::MaxCols;
}
} // namespace

int mx_init(const char *name, int rows, int cols) {
    if (!dimensions(rows,cols)) return -1;
    mx_destroy();
    s.rows=rows;
    s.cols=cols;
    s.dirty=true;
    label(s.session,name);
    newWindow();
    return s.win?0:-1;
}

int mx_resize(int rows, int cols) {
    if (!dimensions(rows,cols)) return -1;
    leaveMode();
    s.rows=rows;
    s.cols=cols;
    s.dirty=true;
    bool ok=true;
    for (auto &w:s.wins) if (w.root && !layout(&w)) ok=false;
    return ok?0:-1;
}

int mx_input(const char *data,int len) {
    s.dirty=true;
    s.detach=false;
    for (int i=0;s.win && i<len && !s.detach;) {
        s.message=nullptr;
        if (s.mode!=Normal) input(data[i++]);
        else if (data[i]==2) {
            s.mode=Prefix;
            s.prompt[0]=0;
            ++i;
        } else {
            int begin=i;
            while (i<len && data[i]!=2) ++i;
            send(data+begin,i-begin);
        }
    }
    return s.detach?1:0;
}

int mx_tick() {
    static char buf[PANE_READ_SIZE];
    for (int i=0;i<Slots;i++) {
        Node *n=s.nodes+i;
        if (!n->grid) continue;
        int got=pane_read(i,buf,sizeof(buf));
        if (got<0) { closePane(n); s.dirty=true; }
        else if (got>0) {
            n->grid->feed(buf,got);
            if (n->win==s.win) s.dirty=true;
        }
    }
    if (!s.win) return -1;
    bool changed=s.dirty;
    s.dirty=false;
    return changed?1:0;
}

int mx_render(char *buf,int cap) {
    if (!s.win || !buf || cap<1) return -1;
    Frame frame{buf,cap,0,false};
    frame.draw();
    if (frame.used>cap) {
        // Per-cell truecolor can exceed the transport budget. Preserve text.
        frame.used=0;
        frame.plain=true;
        frame.draw();
    }
    return frame.used<=cap?frame.used:-1;
}

void mx_destroy() {
    for (int i=0;i<Slots;i++) if (s.nodes[i].grid) release(s.nodes+i);
    free(s.paste);
    s={};
}
