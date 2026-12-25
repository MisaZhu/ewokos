#ifndef EWOK_WIDGET_TERMINAL_GRID_H
#define EWOK_WIDGET_TERMINAL_GRID_H

// A bounded cell surface with no dependency on a window server, PTY or JS.
// Feed arbitrary byte boundaries. Only visible runs are exported for painting.
#include <stdint.h>
#if __has_include(<ewoksys/terminal_cells.h>)
#include <ewoksys/terminal_cells.h>
#else
#include "../../../../../basic/libc/libewoksys/ewoksys/include/ewoksys/terminal_cells.h"
#endif
#include <stdlib.h>
#include <string.h>

namespace Ewok {
class TerminalGrid {
    friend class FootGrid; // Alternate VT frontend, same cell, resize and paint operations.
public:
    enum { MaxRows=160, MaxCols=320, History=256,
           Bold=1, Underline=2, Inverse=4, Selected=8, Wide=16, Tail=32 };
    struct Ink {
        // Zero means the theme's default. Explicit RGB carries a high bit.
        uint32_t fg,bg;
        unsigned flags;
    };
    struct Cell { uint32_t code,mark; Ink ink; };
private:
    static int limit(int x,int lo,int hi) { return x<lo?lo:x>hi?hi:x; }
    struct Screen {
        Cell *data;
        int rows,cols,stride,capacity,first,lines,offset,x,y,saveX,saveY,top,bottom,desired;
        bool pending,wrapped[MaxRows+History];
        Ink saved;
        int index(int y) const { return (first+y+capacity)%capacity; }
        Cell *line(int y) const { return data+index(y)*stride; }
        void moveLine(int to,int from) {
            memcpy(line(to),line(from),stride*sizeof(Cell));
            wrapped[index(to)]=wrapped[index(from)];
        }
        void forgetRight(int row) {
            memset(line(row)+cols,0,(stride-cols)*sizeof(Cell));
            wrapped[index(row)]=false;
        }
        static void repair(Cell *p,int cols) {
            for(int i=0;i<cols;i++) {
                if((p[i].ink.flags&Wide) && (i+1==cols || !(p[i+1].ink.flags&Tail)))p[i]={};
                if((p[i].ink.flags&Tail) && (!i || !(p[i-1].ink.flags&Wide)))p[i]={};
            }
        }
        bool allocate(const Screen &old,int h,int w,int back) {
            // Keep the largest width reached by this tab. The extra cell
            // stores a wide lead hidden by a cut between its two columns.
            stride=w+1>old.stride?w+1:old.stride;
            data=(Cell*)calloc((h+back)*stride,sizeof(Cell));
            if(!data)return false;
            rows=h; cols=w; capacity=h+back; bottom=h-1;
            // Shrink below the caret first. Preserve clipped rows above it
            // in history, then reveal them again when height increases.
            int delta=old.rows>h ? limit(old.y-h+1,0,old.rows-h) :
                -limit(h-old.rows,0,old.lines);
            lines=limit(old.lines+delta,0,back);
            offset=limit(old.offset,0,lines);
            int column=old.desired?old.desired:old.x+int(old.pending);
            x=limit(column,0,w-1); y=limit(old.y-delta,0,h-1);
            desired=column>=w?column:0;
            pending=column>=w;
            saveX=old.saveX; saveY=limit(old.saveY-delta,0,h-1);
            saved=old.saved;
            for(int i=-lines;i<h && i+delta<old.rows;i++) {
                Cell *dst=line(i),*src=old.line(i+delta);
                memcpy(dst,src,(old.stride-1)*sizeof(Cell));
                if(src[old.stride-1].ink.flags&Wide)dst[old.cols-1]=src[old.stride-1];
                if(dst[w-1].ink.flags&Wide) {
                    dst[stride-1]=dst[w-1];
                    dst[w-1]={};
                }
                wrapped[index(i)]=old.wrapped[old.index(i+delta)];
            }
            return true;
        }
    };
    Screen main{},alt{};
    Screen *active=&main;
    Ink pen{};
    enum State { Text, Escape, Csi, Ignore, IgnoreEsc, Charset } state=Text;
    int args[24]{},count=0,need=0;
    uint32_t rune=0,minimum=0;
    bool priv=false,invalid=false,crOnLF=true,wrap=true,show=true,app=false,paste=false;
    int begin=-1,end=-1;
    void erase(int row,int from,int to,bool overwrite=false) {
        Screen &s=*active;
        Cell *p=s.line(row);
        if(from>=to)return;
        if(from>0 && (p[from].ink.flags&Tail))--from;
        if(to<s.cols && (p[to].ink.flags&Tail))++to;
        if(to==s.cols) {
            if(!overwrite)s.forgetRight(row);
            else if(p[s.stride-1].ink.flags&Wide) {
                // Replacing the visible half invalidates its hidden tail.
                p[s.stride-1]=p[s.cols]={};
            }
        }
        while(from<to)p[from++]={0,0,{0,pen.bg,0}};
    }
    void shift(int top,int bottom,int n,bool up,bool remember=false) {
        Screen &s=*active;
        n=limit(n,0,bottom-top+1);
        if(remember && up && top==0 && bottom==s.rows-1) {
            s.first=(s.first+n)%s.capacity;
            s.lines=limit(s.lines+n,0,s.capacity-s.rows);
            if(s.offset)s.offset=limit(s.offset+n,0,s.lines);
        } else if(up) {
            for(int i=top;i<=bottom-n;i++)
                s.moveLine(i,i+n);
        } else {
            for(int i=bottom;i>=top+n;i--)
                s.moveLine(i,i-n);
        }
        for(int i=0;i<n;i++)erase(up?bottom-i:top+i,0,s.cols);
    }
    void newline(bool reverse=false) {
        Screen &s=*active;
        s.desired=0; s.pending=false;
        if(s.y==(reverse?s.top:s.bottom))shift(s.top,s.bottom,1,!reverse,true);
        else s.y=limit(s.y+(reverse?-1:1),0,s.rows-1);
    }
    void put(uint32_t u) {
        Screen &s=*active;
        if(u==0x200d || u==0xfeff || u==0x200b)return;
        int width=terminal_cell_width(u);
        if(width==0) {
            int i=s.x-(s.pending?0:1);
            Cell *p=s.line(s.y);
            if(i>0 && (p[i].ink.flags&Tail))--i;
            if(i>=0 && p[i].code)p[i].mark=u;
            return;
        }
        s.desired=0;
        bool wide=width==2;
        if(wide && (s.cols==1 || (!wrap && s.x==s.cols-1))) { wide=false; u=0xfffd; }
        if(s.pending || (wide && s.x==s.cols-1)) {
            s.wrapped[s.index(s.y)]=true;
            s.x=0; newline();
        }
        int next=s.x+(wide?2:1);
        erase(s.y,s.x,next,true);
        Cell *p=s.line(s.y)+s.x;
        p[0]={u,0,pen};
        if(wide) { p[0].ink.flags|=Wide; p[1].ink.flags=Tail; }
        s.pending=wrap && next==s.cols;
        s.x=next==s.cols?next-1:next;
    }
    static uint32_t rgb(int r,int g,int b) {
        return 0x1000000u | (limit(r,0,255)<<16) | (limit(g,0,255)<<8) | limit(b,0,255);
    }
    static int ramp(int n) { return n==0?0:55+n*40; }
    static uint32_t palette(int n) {
        static const uint32_t basic[16]={
            0x161922,0xe4505a,0x47c179,0xe2b75a,0x719dfa,0xc48cec,0x55cfde,0xd9deed,
            0x747c91,0xff7d87,0x76e7a9,0xffdf8c,0x9bc0ff,0xe7b2ff,0x86edff,0xffffff};
        if(n<16)return 0x1000000u|basic[n];
        if(n>=232) { int v=8+(n-232)*10; return rgb(v,v,v); }
        n-=16;
        return rgb(ramp(n/36),ramp((n/6)%6),ramp(n%6));
    }
    void style() {
        for(int i=0;i<count;i++) {
            int a=args[i];
            if(!a)pen={};
            else if(a==1)pen.flags|=Bold;
            else if(a==4)pen.flags|=Underline;
            else if(a==7)pen.flags|=Inverse;
            else if(a==22)pen.flags&=~Bold;
            else if(a==24)pen.flags&=~Underline;
            else if(a==27)pen.flags&=~Inverse;
            else if(a==39)pen.fg=0;
            else if(a==49)pen.bg=0;
            else if(a>=30 && a<=37)pen.fg=palette(a-30);
            else if(a>=40 && a<=47)pen.bg=palette(a-40);
            else if(a>=90 && a<=97)pen.fg=palette(a-90+8);
            else if(a>=100 && a<=107)pen.bg=palette(a-100+8);
            else if((a==38 || a==48) && i+1<count) {
                uint32_t &color=a==38?pen.fg:pen.bg;
                int mode=args[++i];
                if(mode==5 && i+1<count)color=palette(args[++i]);
                else if(mode==2 && i+3<count) {
                    color=rgb(args[i+1],args[i+2],args[i+3]); i+=3;
                }
            }
        }
    }
    void alternate(bool enable) {
        if(enable==(active==&alt))return;
        if(enable) {
            if(!alt.allocate({},main.rows,main.cols,0))return;
            active=&alt;
        } else {
            free(alt.data);
            alt={};
            active=&main;
        }
    }
    void save() {
        Screen &s=*active;
        s.saveX=s.x; s.saveY=s.y; s.saved=pen;
    }
    void restore() {
        Screen &s=*active;
        s.x=limit(s.saveX,0,s.cols-1); s.y=s.saveY; s.desired=0; s.pending=false; pen=s.saved;
    }
    void command(unsigned char ch) {
        Screen &s=*active;
        int a=args[0],n=a?a:1,b=count>1?args[1]:0;
        if(priv) {
            if(ch!='h' && ch!='l')return;
            bool on=ch=='h';
            for(int i=0;i<count;i++)switch(args[i]) {
                case 1: app=on; break;
                case 7: wrap=on; if(!on) { active->pending=false; active->desired=0; } break;
                case 25: show=on; break;
                case 47: case 1047: case 1049: alternate(on); break;
                case 2004: paste=on; break;
            }
            return;
        }
        if(ch=='m') { style(); return; }
        s.desired=0; s.pending=false;
        switch(ch) {
        case 'h': case 'l': if(a==20)crOnLF=ch=='h'; break;
        case 'A': case 'F': s.y-=n; if(ch=='F')s.x=0; break;
        case 'B': case 'e': case 'E': s.y+=n; if(ch=='E')s.x=0; break;
        case 'C': case 'a': s.x+=n; break;
        case 'D': s.x-=n; break;
        case 'G': case 96: s.x=n-1; break;
        case 'd': s.y=n-1; break;
        case 'H': case 'f': s.x=b?b-1:0; s.y=n-1; break;
        case 's': save(); break;
        case 'u': restore(); break;
        case 'r':
            if(!b)b=s.rows;
            if(n<b && b<=s.rows) { s.top=n-1; s.bottom=b-1; s.x=s.y=0; }
            break;
        case 'J':
            if(a==3)s.offset=s.lines=0;
            else if(a<=2) {
                if(a!=0)for(int i=0;i<s.y;i++)erase(i,0,s.cols);
                erase(s.y,a==0?s.x:0,a==1?s.x+1:s.cols);
                if(a!=1)for(int i=s.y+1;i<s.rows;i++)erase(i,0,s.cols);
            }
            break;
        case 'K': if(a<=2)erase(s.y,a==0?s.x:0,a==1?s.x+1:s.cols); break;
        case 'X': erase(s.y,s.x,limit(s.x+n,0,s.cols)); break;
        case 'S': case 'T': shift(s.top,s.bottom,n,ch=='S',true); break;
        case 'M': case 'L':
            if(s.y>=s.top && s.y<=s.bottom)shift(s.y,s.bottom,n,ch=='M');
            break;
        case '@': case 'P': {
            Cell *p=s.line(s.y);
            n=limit(n,1,s.cols-s.x);
            int len=s.cols-s.x-n;
            if(ch=='@')memmove(p+s.x+n,p+s.x,len*sizeof(Cell));
            else memmove(p+s.x,p+s.x+n,len*sizeof(Cell));
            int from=ch=='@'?s.x:s.cols-n;
            for(int i=from;i<from+n;i++)p[i]={0,0,{0,pen.bg,0}};
            s.forgetRight(s.y);
            Screen::repair(p,s.cols);
            break;
        }
        }
        s.x=limit(s.x,0,s.cols-1);
        s.y=limit(s.y,0,s.rows-1);
    }
    void byte(unsigned char c) {
        if(state==Ignore || state==IgnoreEsc) {
            if(c==7 || (state==IgnoreEsc && c=='\\'))state=Text;
            else state=c==27?IgnoreEsc:Ignore;
            return;
        }
        if(need) {
            if((c&0xc0)==0x80) {
                rune=(rune<<6)|(c&63);
                if(!--need)put(rune<minimum || rune>0x10ffff || (rune>=0xd800 && rune<=0xdfff)?0xfffd:rune);
                return;
            }
            need=0; put(0xfffd);
        }
        if(c==27) { state=Escape; return; }
        Screen &s=*active;
        if(state==Escape) {
            state=Text;
            switch(c) {
            case '[': state=Csi; priv=invalid=false; count=1; args[0]=0; break;
            case ']': case 'P': case '^': case '_': state=Ignore; break;
            case '(': case ')': case '#': state=Charset; break;
            case '7': save(); break;
            case '8': restore(); break;
            case 'M': newline(true); break;
            case 'D': newline(); break;
            case 'E': s.x=0; newline(); break;
            case 'c': alternate(false); clear(); break;
            }
        } else if(state==Charset)state=Text;
        else if(state==Csi) {
            if(c=='?')priv=true;
            else if(c>='0' && c<='9') {
                int &v=args[count-1];
                v=limit(v*10+c-'0',0,65535);
            } else if(c==';') {
                if(count==24)invalid=true;
                else args[count++]=0;
            } else if(c>=64 && c<=126) {
                state=Text;
                if(!invalid)command(c);
            } else invalid=true;
        } else if(c<32 || c==127) {
            if(c>=8 && c<=13)s.desired=0;
            if(c==13) { s.x=0; s.pending=false; }
            // EwokOS starts PTYs in raw mode. The shell emits LF without CR.
            else if(c==10 || c==11 || c==12) { if(crOnLF)s.x=0; newline(); }
            else if(c==8) {
                // The shell counts cells, including a pending wrap at the
                // right edge. Back across soft wraps but never a hard LF.
                if(s.pending)s.pending=false;
                else if(s.x>0)--s.x;
                else if(s.y>s.top && s.wrapped[s.index(s.y-1)]) {
                    --s.y; s.x=s.cols-1;
                }
            }
            else if(c==9) { s.x=limit((s.x/8+1)*8,0,s.cols-1); s.pending=false; }
        } else if(c<128)put(c);
        else if(c>=194 && c<=244) {
            need=c<224?1:c<240?2:3;
            minimum=need==1?128:need==2?2048:65536;
            rune=c&(63>>need);
        } else put(0xfffd);
    }
public:
    TerminalGrid()=default;
    TerminalGrid(const TerminalGrid&)=delete;
    TerminalGrid& operator=(const TerminalGrid&)=delete;
    ~TerminalGrid() { free(main.data); free(alt.data); }
    int rows() const { return active->rows; }
    int cols() const { return active->cols; }
    int history() const { return active->lines; }
    int offset() const { return active->offset; }
    int x() const { return active->x; }
    int y() const { return active->y; }
    bool cursor() const { return show && !offset(); }
    bool application() const { return app; }
    bool bracketed() const { return paste; }
    bool selected() const { return begin>=0; }
    const Cell *visible(int row) const { return active->line(row-offset()); }
    bool resize(int h,int w) {
        if(h<1 || w<1 || h>MaxRows || w>MaxCols)return false;
        if(h==rows() && w==cols())return true;
        Screen a{},b{};
        if(!a.allocate(main,h,w,History))return false;
        if(alt.data && !b.allocate(alt,h,w,0)) { free(a.data); return false; }
        free(main.data); free(alt.data);
        main=a; alt=b;
        deselect();
        return true;
    }
    void clear() {
        Screen &s=*active;
        if(!s.data)return;
        memset(s.data,0,s.capacity*s.stride*sizeof(Cell));
        memset(s.wrapped,0,sizeof(s.wrapped));
        s.desired=s.first=s.offset=s.lines=s.x=s.y=s.saveX=s.saveY=s.top=0;
        s.bottom=s.rows-1; s.pending=false; s.saved=pen={};
        state=Text; need=0; app=paste=false; crOnLF=wrap=show=true;
        deselect();
    }
    void feed(const void *data,size_t n) {
        if(!rows() || !n)return;
        deselect();
        auto p=static_cast<const unsigned char*>(data);
        for(size_t i=0;i<n;i++)byte(p[i]);
    }
    void scroll(int delta) {
        int next=offset()+limit(delta,-history(),history());
        next=limit(next,0,history());
        if(next!=offset()) { deselect(); active->offset=next; }
    }
    void deselect() { begin=end=-1; }
    void select(int x1,int y1,int x2,int y2) {
        if(!rows())return;
        begin=limit(y1,0,rows()-1)*cols()+limit(x1,0,cols()-1);
        end=limit(y2,0,rows()-1)*cols()+limit(x2,0,cols()-1);
        if(end<begin) { int tmp=begin; begin=end; end=tmp; }
        if(visible(begin/cols())[begin%cols()].ink.flags&Tail)--begin;
        if(visible(end/cols())[end%cols()].ink.flags&Wide)++end;
    }
    static int encode(char *s,uint32_t u) {
        if(u<128) { s[0]=(char)u; return 1; }
        int n=u<2048?2:u<65536?3:4;
        for(int i=n-1;i;i--) { s[i]=(char)(0x80|(u&63)); u>>=6; }
        s[0]=(char)((n==2?0xc0:n==3?0xe0:0xf0)|u);
        return n;
    }
    static int append(char *s,const Cell &c) {
        int n=encode(s,c.code?c.code:32);
        return n+(c.mark?encode(s+n,c.mark):0);
    }
    // Caller supplies at least rows*(8*cols+1)+1 bytes.
    int copy(char *out) const {
        int start=selected()?begin:0,last=selected()?end:rows()*cols()-1;
        int used=0;
        if(rows())for(int y=start/cols();y<=last/cols();y++) {
            const Cell *p=visible(y);
            int a=y==start/cols()?start%cols():0,b=y==last/cols()?last%cols()+1:cols();
            while(b>a && (!p[b-1].code || p[b-1].code==32) && !(p[b-1].ink.flags&Tail))--b;
            for(int i=a;i<b;i++)if(!(p[i].ink.flags&Tail))used+=append(out+used,p[i]);
            if(y<last/cols() && !active->wrapped[active->index(y-offset())])out[used++]='\n';
        }
        while(used && out[used-1]=='\n')--used;
        out[used]=0;
        return used;
    }
    template<class Emit> bool paint(Emit emit) const {
        char text[8*MaxCols+1];
        for(int y=0;y<rows();y++) {
            const Cell *p=visible(y);
            for(int x=0;x<cols();) {
                Ink ink=p[x].ink;
                if(ink.flags&Tail) { ++x; continue; }
                int pos=y*cols()+x;
                if(pos>=begin && pos<=end)ink.flags|=Selected;
                if(!ink.bg && !(ink.flags&(Selected|Inverse|Underline)) && !p[x].code) { ++x; continue; }
                int start=x,n=append(text,p[x]);
                x+=ink.flags&Wide?2:1;
                if(!(ink.flags&Wide) && !p[start].mark)
                    while(x<cols() && p[x].code && !p[x].mark && p[x].ink.flags==p[start].ink.flags &&
                        p[x].ink.fg==ink.fg && p[x].ink.bg==ink.bg &&
                        y*cols()+x!=begin && y*cols()+x!=end+1) {
                        n+=append(text+n,p[x]); ++x;
                    }
                text[n]=0;
                if(!emit(y,start,x-start,text,ink))return false;
            }
        }
        return true;
    }
};
}
#endif
