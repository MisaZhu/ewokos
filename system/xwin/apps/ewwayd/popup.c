#include "lock.h"
#include "state.h"
#include <stdlib.h>

/* xdg-shell v1. One transient per parent. Positioner properties are copied
 * when get_popup is processed, so the positioner can be reused or destroyed. */
static int position(peer_t *p,unsigned op,const word *a,unsigned n) {
    positioner_t *z=&p->conn->positioner;
    if(!op && !n) return remove_id(p,&p->id[POSITIONER]);
    if(op==1 && n==2 && a[0] && a[0]<=MAX_SIDE && a[1] && a[1]<=MAX_SIDE) {
        z->w=a[0]; z->h=a[1];
    } else if(op==2 && n==4 && (int)a[2]>0 && (int)a[3]>0) {
        z->ax=a[0]; z->ay=a[1]; z->aw=a[2]; z->ah=a[3];
    } else if(op==3 && n==1 && a[0]<=8) z->anchor=a[0];
    else if(op==4 && n==1 && a[0]<=8) z->gravity=a[0];
    else if(op==5 && n==1 && a[0]<=63) z->adjust=a[0];
    else if(op==6 && n==2) { z->ox=a[0]; z->oy=a[1]; }
    else return -1;
    return 0;
}

static int placement(int dir,int gravity,int length,int extent) {
    return (dir<0 ? 0:dir>0 ? length:length/2)-
           (gravity<0 ? extent:gravity>0 ? 0:extent/2);
}

static int axis(int pos,int length,int dir,int gravity,int offset,int flags,
                int origin,int limit,int *extent) {
    int64_t base=(int64_t)pos+offset+origin;
    int64_t x=base+placement(dir,gravity,length,*extent);
    if((flags&4) && (x<0 || x+*extent>limit)) {
        int64_t flipped=base+placement(-dir,-gravity,length,*extent);
        if(flipped>=0 && flipped+*extent<=limit) x=flipped;
    }
    if(flags&1) {
        if(x+*extent>limit) x=limit-*extent;
        if(x<0) x=0;
    }
    if((flags&16) && x<limit && x+*extent>0) {
        if(x<0) { *extent+=(int)x; x=0; }
        if(x+*extent>limit) *extent=limit-(int)x;
    }
    /* Bound arithmetic even for hostile offsets outside the desktop. */
    return x-origin < -65536 ? -65536:x-origin>65536 ? 65536:(int)(x-origin);
}

static int get_popup(peer_t *p,const word *a) {
    static const int dx[]={0,0,0,-1,1,-1,-1,1,1};
    static const int dy[]={0,-1,1,0,0,-1,1,-1,1};
    connection_t *c=p->conn;
    positioner_t *z=&c->owner->positioner;
    popup_t *m=&c->popup;
    if(!c->pixels || !z->w || !z->aw || !a[1] || a[1]!=p->id[XDG] ||
            !a[2] || a[2]!=c->owner->peer.id[POSITIONER] || m->dismissed || create(p,POP_ROLE,a[0])) return -1;
    m->w=z->w; m->h=z->h;
    m->x=axis(z->ax,z->aw,dx[z->anchor],dx[z->gravity],z->ox,z->adjust,p->x,desktop_w,&m->w);
    m->y=axis(z->ay,z->ah,dy[z->anchor],dy[z->gravity],z->oy,z->adjust>>1,p->y,desktop_h,&m->h);
    return 0;
}

void popup_clear(peer_t *p) {
    popup_t *m=&p->conn->popup;
    free(m->map.raw);
    m->map.raw=NULL;
    if(m->pixels) {
        input_popup_leave(p);
        update_outputs(p,p->id[POP_SURFACE],&m->entered,0,0,0,0);
        free(m->pixels);
        m->pixels=NULL;
        scene_damage((grect_t){p->x+m->x,p->y+m->y,m->w,m->h});
    }
    if(p->id[POP_ROLE]) m->dismissed=1;
    m->pending=NULL;
    m->attached=m->grab=0;
}

int popup_hit(peer_t *p,int x,int y) {
    popup_t *m=&p->conn->popup;
    int u=x-p->x-m->x,v=y-p->y-m->y;
    return m->pixels && u>=0 && u<m->w && v>=0 && v<m->h;
}

word pointer_surface(peer_t *p,int *u,int *v) {
    if(!popup_hit(p,p->x+*u,p->y+*v)) return p->id[SURFACE];
    *u-=p->conn->popup.x;
    *v-=p->conn->popup.y;
    return p->id[POP_SURFACE];
}

int popup_click(int x,int y) {
    int consumed=0;
    for(unsigned i=0;i<CLIENTS;i++) {
        peer_t *p=&clients[i].peer;
        if(clients[i].popup.pixels && !popup_hit(p,x,y)) {
            consumed|=clients[i].popup.grab;
            queue(p,p->id[POP_ROLE],1,NULL,0);
            popup_clear(p);
        }
    }
    return consumed;
}

static int commit_popup(peer_t *p) {
    popup_t *m=&p->conn->popup;
    if(!p->id[POP_ROLE] || !p->conn->pixels) return -1;
    if(m->dismissed) return 0;
    if(lock_active()) {
        if(m->pending) queue(p,m->pending->id,0,NULL,0);
        popup_clear(p);
        return queue(p,p->id[POP_ROLE],1,NULL,0);
    }
    if(p->id[POP_FRAME]) m->frame=1;
    if(!m->serial) {
        if(m->pending) return -1;
        m->serial=next_serial();
        if(queue(p,p->id[POP_ROLE],0,(word[]){m->x,m->y,m->w,m->h},4)) return -1;
        return queue(p,p->id[POP_XDG],0,&m->serial,1);
    }
    unsigned w=m->w,h=m->h;
    if(!m->attached) {
        if(m->pixels && m->map.dirty) {
            if(mapped_snapshot(p->conn,&m->map,NULL,&m->pixels,&w,&h,1)<0) return -1;
            scene_damage((grect_t){p->x+m->x,p->y+m->y,m->w,m->h});
        }
        return 0;
    }
    buffer_t *b=m->pending;
    if(!b) { popup_clear(p); return 0; }
    if(!m->ack) return -1;
    int mapped=mapped_snapshot(p->conn,&m->map,b,&m->pixels,&w,&h,1);
    if(mapped<0) return -1;
    if(!mapped) {
        if(!m->pixels && !session_budget(p->conn,b->w*b->h*4,1)) return -1;
        if(!m->pixels) m->pixels=malloc(b->w*b->h*4);
        if(!m->pixels) return -1;
        for(unsigned y=0;y<b->h;y++)
            memcpy(m->pixels+y*b->w,b->pool->data+b->offset+y*b->stride,b->w*4);
        if(b->format) for(unsigned i=0;i<b->w*b->h;i++) m->pixels[i]|=0xff000000u;
    }
    m->pending=NULL;
    m->attached=0;
    scene_damage((grect_t){p->x+m->x,p->y+m->y,m->w,m->h});
    return queue(p,b->id,0,NULL,0);
}

int popup_request(peer_t *p,unsigned k,unsigned op,const word *a,unsigned n) {
    popup_t *m=&p->conn->popup;
    if(k==POSITIONER) return position(p,op,a,n);
    if(k==POP_XDG) {
        if(!op && !n && !p->id[POP_ROLE]) return remove_id(p,&p->id[k]);
        if(op==2 && n==3) return get_popup(p,a);
        if(op==3 && n==4 && (int)a[2]>0 && (int)a[3]>0) return 0;
        if(op==4 && n==1 && m->serial && a[0]==m->serial && !m->ack) { m->ack=1; return 0; }
        return -1;
    }
    if(k==POP_ROLE) {
        if(!op && !n) {
            popup_clear(p);
            return remove_id(p,&p->id[k]);
        }
        if(op==1 && n==2 && !m->pixels && !m->grab && a[0] && a[0]==p->id[SEAT] &&
                a[1] && a[1]==p->press_serial && p==focus) { m->grab=1; return 0; }
        return -1;
    }
    if(!op && !n && !p->id[POP_XDG]) {
        popup_clear(p);
        *m=(popup_t){0};
        if(p->id[POP_FRAME] && remove_id(p,&p->id[POP_FRAME])) return -1;
        int rc=remove_id(p,&p->id[k]);
        if(!p->id[SURFACE]) {
            connection_t *w=p->conn;
            memset(w,0,sizeof(*w));
            w->fd=-1;
        }
        return rc;
    }
    if(op==1 && n==3 && !a[1] && !a[2]) {
        m->attached=1;
        m->pending=NULL;
        for(unsigned i=0;i<BUFFERS;i++)
            if(a[0] && p->conn->owner->buffers[i].id==a[0]) m->pending=&p->conn->owner->buffers[i];
        return a[0] && !m->pending ? -1:0;
    }
    if(op==2 && n==4) return 0;
    if(op==3 && n==1) return create(p,POP_FRAME,a[0]);
    if((op==4 || op==5) && n==1 && !a[0]) return 0;
    if(op==6 && !n) return commit_popup(p);
    return -1;
}

void popup_paint(peer_t *p,graph_t *g) {
    popup_t *m=&p->conn->popup;
    if(!m->pixels) return;
    int x=p->x+m->x,y=p->y+m->y;
    grect_t area=intersection(g->clip,(grect_t){x,y,m->w,m->h});
    for(int j=area.y-y;j<area.y-y+area.h;j++) {
        for(int i=area.x-x;i<area.x-x+area.w;i++) {
            word src=m->pixels[j*m->w+i],*dst=g->buffer+(y+j)*g->w+x+i;
            unsigned inv=255-(src>>24);
            word result=0xff000000;
            for(int shift=0;shift<24;shift+=8) {
                unsigned v=((src>>shift)&255)+(((*dst>>shift)&255)*inv+127)/255;
                result|=(v>255 ? 255:v)<<shift;
            }
            *dst=result;
        }
    }
}
