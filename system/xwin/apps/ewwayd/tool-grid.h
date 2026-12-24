#pragma once

/* Desktop tools use dp throughout. Keep draw, hit and keyboard navigation on
 * one set of item rectangles. A calculator's last button spans two columns. */
enum { GRID_OUT=-3, GRID_CLOSE=-2, GRID_BLANK=-1 };
typedef struct { int x,y,w,h; } tool_rect_t;
typedef struct { tool_rect_t panel; int row,body,cols,count,history; } tool_grid_t;

static inline tool_grid_t tool_grid(int sw,int sh,int page) {
    int w=560,rows=3,cols=3,head=82,foot=14,row=60,count=9;
    if(page==TOOL_SESSION) { w=520; rows=cols=2; head=136; foot=18; row=62; count=4; }
    if(page==TOOL_PLUGINS) { w=576; head=168; foot=16; }
    if(page==TOOL_CALC || page==TOOL_CLIPS) {
        rows=5; cols=4; count=page==TOOL_CALC ? 19:7;
    }
    if(w>sw-24) w=sw-24;
    if(head+foot+row*rows>sh-16) row=(sh-16-head-foot)/rows;
    if(row<44) { row=44; head=sh-16-foot-row*rows; }
    int h=head+foot+rows*row;
    return (tool_grid_t){{(sw-w)/2,(sh-h)/2,w,h},row,head,cols,count,page==TOOL_CLIPS};
}

static inline tool_rect_t tool_rect(tool_grid_t m,int i) {
    tool_rect_t p=m.panel;
    if(i==GRID_CLOSE) return (tool_rect_t){p.x+p.w-88,p.y+4,80,44};
    int row=i/m.cols,col=i%m.cols,n=m.cols;
    if(m.history) {
        row=i<4 ? i:4;
        n=i<4 ? 1:3;
        col=i<4 ? 0:i-4;
    }
    int a=col*(p.w-16)/n;
    int b=i==m.count-1 ? p.w-16:(col+1)*(p.w-16)/n;
    return (tool_rect_t){p.x+8+a,p.y+m.body+row*m.row,b-a,m.row};
}

static inline int tool_contains(tool_rect_t r,int x,int y) {
    return x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h;
}

static inline int tool_hit(tool_grid_t m,int x,int y) {
    if(!tool_contains(m.panel,x,y)) return GRID_OUT;
    if(tool_contains(tool_rect(m,GRID_CLOSE),x,y)) return GRID_CLOSE;
    for(int i=0;i<m.count;i++) if(tool_contains(tool_rect(m,i),x,y)) return i;
    return GRID_BLANK;
}

/* Clamp vertical moves to the last key of the target row. Allow a clipboard
 * page with fewer than four entries to skip the unused rows. */
static inline int tool_step(tool_grid_t m,int pos,int delta,unsigned mask) {
    int columns=m.history ? 1:m.cols;
    for(int i=0;i<m.count;i++) {
        if(pos<0) pos=delta<0 ? m.count-1:0;
        else if(delta==columns && columns>1 && pos+columns>=m.count &&
                pos/columns<(m.count-1)/columns) pos=m.count-1;
        else if(delta==columns && columns>1 && pos/columns==(m.count-1)/columns) pos%=columns;
        else if(delta==-columns && columns>1 && pos<columns) {
            pos+=((m.count-1)/columns)*columns;
            if(pos>=m.count) pos=m.count-1;
        } else pos=(pos+delta+m.count)%m.count;
        if(mask&(1u<<pos)) return pos;
    }
    return GRID_BLANK;
}
