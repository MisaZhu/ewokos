#ifndef EWOK_WIDGET_NATIVE_SURFACE_H
#define EWOK_WIDGET_NATIVE_SURFACE_H

// A headless Widget++ backend. A client lends a framebuffer and text metrics
// for one frame. No XWin, native window creation, event loop or process globals.
#include <stdint.h>
#include <stddef.h>

namespace Ewok { namespace NativeSurface {

inline int clamp(int value, int hi) {
    return value < 0 ? 0 : value > hi ? hi : value;
}

struct Viewport {
    int offset, limit;
    bool scroll(int step) {
        int next = step > limit-offset ? limit : step < -offset ? 0 : offset+step;
        if(next==offset) return false;
        offset=next;
        return true;
    }
    // Pixels/second. Integrate with bounded elapsed time and friction so a
    // delayed frame never jumps across a whole document after a resume.
    int coast(int velocity,int elapsed) {
        if(elapsed<=0 || elapsed>100 || velocity==0)return 0;
        int ms=clamp(elapsed,40);
        int speed=velocity>12000?12000:velocity<-12000?-12000:velocity;
        int step=(speed*ms+(speed>0?500:-500))/1000;
        if(!step || !scroll(step) || offset==0 || offset==limit)return 0;
        return speed*(100-ms/2)/100;
    }
};

// Fixed-height row model. The trailing index is exclusive. No per-item storage.
struct Band {
    int first, end, offset;
    static Band visible(int rows, int extent, int height, int requested, int overscan=6) {
        if(rows<=0 || extent<=0 || height<=0) return {0,0,0};
        int64_t total=int64_t(rows)*extent;
        int offset=clamp(requested, total<=height ? 0 :
            total-height>INT32_MAX ? INT32_MAX : int(total-height));
        int first=clamp(offset/extent-overscan,rows);
        int64_t last=(int64_t(offset)+height-1)/extent+1+overscan;
        return {first,last>rows ? rows : int(last),offset};
    }
};

// Positions use UTF-16 indices for TSX and never split a scalar. Input strings
// come from the UTF-8 conversion of the owner's string (also used by graph).
struct Scalar {
    int bytes, units;
    static Scalar read(const char *s, int length) {
        unsigned lead=(unsigned char)*s;
        int n=lead<0xc2 || lead>0xf4 ? 1 : lead<0xe0 ? 2 : lead<0xf0 ? 3 : 4;
        if(n>length) n=1;
        for(int i=1;i<n;i++) if((s[i]&0xc0)!=0x80) n=1;
        return {n,n==4 ? 2 : 1};
    }
};

// These are splice instructions, so an application may reject an edit without
// pushing document state into the compositor or leaking it across controls.
struct Edit {
    enum Action { Insert, Backspace, SelectAll, Left, Right, Delete, Home, End, Place };
    int begin, end, cursor, anchor;
    static Edit plan(const char *s,int bytes,Action op,int cursor,int anchor,bool extend) {
        int previous=0,next=0,length=0,home=0,end=-1;
        if(cursor<0)cursor=0;
        if(anchor<0)anchor=0;
        for(int i=0;i<bytes;) {
            Scalar c=Scalar::read(s+i,bytes-i);
            if(cursor>length && cursor<length+c.units)cursor=length;
            if(anchor>length && anchor<length+c.units)anchor=length;
            if(length<cursor)previous=length;
            if(length<=cursor)next=length+c.units;
            if(s[i]=='\n') {
                if(length<cursor)home=length+1;
                else if(end<0)end=length;
            }
            length+=c.units;
            i+=c.bytes;
        }
        cursor=clamp(cursor,length);
        anchor=clamp(anchor,length);
        int a=cursor<anchor?cursor:anchor, b=cursor<anchor?anchor:cursor;
        switch(op) {
        case SelectAll:return {0,0,length,0};
        case Insert:case Backspace:case Delete:
            if(a==b) {
                if(op==Backspace)a=previous;
                if(op==Delete)b=next;
            }
            return {a,b,a,a};
        case Left:cursor=!extend && a<b?a:previous;break;
        case Right:cursor=!extend && a<b?b:next;break;
        case Home:cursor=home;break;
        case End:cursor=end<0?length:end;break;
        case Place:break;
        }
        return {0,0,cursor,extend?anchor:cursor};
    }
};

struct Line {
    int begin, end, width;
};

// No geometry is retained between documents. Callers cache the projections
// by (text, width, font) and only submit visible rows to the paint cache.
template<class Width,class Emit>
void layout(const char *s,int bytes,int width,Width measure,Emit emit) {
    int pos=0,begin=0,used=0,lineBytes=0;
    for(int i=0;i<bytes;) {
        Scalar c=Scalar::read(s+i,bytes-i);
        bool newline=s[i]=='\n';
        int advance=newline?0:measure(s+i,c.bytes);
        // Keep every individual NSH text run below its 4096-byte ABI limit.
        int displayBytes=c.units==2 ? 10 : s[i]=='\t' ? 4 : c.bytes;
        if(newline || (pos!=begin && (used+advance>width || lineBytes+displayBytes>4096))) {
            emit(Line{begin,pos,used});
            begin=pos+(newline?1:0);
            used=lineBytes=0;
        }
        if(!newline) { used+=advance; lineBytes+=displayBytes; }
        pos+=c.units;
        i+=c.bytes;
    }
    emit(Line{begin,pos,used});
}

// Caller-supplied integral rectangle type. The frame bounds are in pixels.
template<class Rect>
struct Region {
    static bool intersectRect(const Rect *a,Rect *b) {
        int r=a->x+a->w < b->x+b->w ? a->x+a->w : b->x+b->w;
        int d=a->y+a->h < b->y+b->h ? a->y+a->h : b->y+b->h;
        if(b->x<a->x)b->x=a->x;
        if(b->y<a->y)b->y=a->y;
        b->w=r-b->x;
        b->h=d-b->y;
        return b->w>0 && b->h>0;
    }
    static constexpr int Capacity=16;
    Rect frame, rects[Capacity];
    int count=0;

    static Rect unite(Rect a,Rect b) {
        int r=a.x+a.w>b.x+b.w?a.x+a.w:b.x+b.w;
        int d=a.y+a.h>b.y+b.h?a.y+a.h:b.y+b.h;
        int x=a.x<b.x?a.x:b.x, y=a.y<b.y?a.y:b.y;
        return {x,y,r-x,d-y};
    }

    // Disjoint clips avoid blending translucent pixels twice. When full,
    // coalesce with the nearest rectangle instead of repainting the window.
    void add(Rect r) {
        if(r.w<=0 || r.h<=0 || !intersectRect(&frame,&r)) return;
        for(;;) {
            int near=-1;
            int64_t cost=INT64_MAX;
            for(int j=0;j<count;j++) {
                Rect both=unite(rects[j],r), intersect=r;
                if(intersectRect(&rects[j],&intersect)) { near=j; cost=-1; break; }
                int64_t extra=(int64_t)both.w*both.h-(int64_t)rects[j].w*rects[j].h-(int64_t)r.w*r.h;
                if(extra<cost) { near=j; cost=extra; }
            }
            if(count<Capacity && cost>0) { rects[count++]=r; return; }
            r=unite(r,rects[near]);
            rects[near]=rects[--count];
        }
    }
};

}} // namespace Ewok::NativeSurface
#endif
