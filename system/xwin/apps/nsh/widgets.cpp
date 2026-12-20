// Widget++ owns the native controls. Taffy supplies absolute client rectangles;
// only the placement of each FIXED container is relative to its parent.
#include <Widget/RootWidget.h>
#include <Widget/Label.h>
#include <Widget/Button.h>
#include <Widget/EditLine.h>
#include <Widget/List.h>
#include <quickjs.h>
extern "C" {
#include "nsh.h"
graph_t *nsh_shader_target(void);
}

using namespace Ewok;
namespace {
enum Kind { View, Caption, Push, Edit, Scroll, Rows, Canvas };
const char *const names[] = {"View","Label","Button","EditLine","Scroll","List","Canvas"};
enum Flags { Press=1, Input=2, Wheel=4, Drag=8, Focus=16 };
constexpr int MaxNodes=4096;

struct Value {
    JSContext *ctx;
    JSValue v;
    Value(JSContext *c, JSValue data):ctx(c),v(data) {}
    ~Value() { JS_FreeValue(ctx,v); }
    Value(const Value&) = delete;
};

struct Paint {
    JSContext *ctx;
    JSValueConst spec;
    grect_t clip;
    bool ok=false;

    bool runs(const char *key,bool lines) {
        Value list(ctx,JS_GetPropertyStr(ctx,spec,key));
        if(JS_IsException(list.v)) return false;
        if(JS_IsUndefined(list.v)) return true;
        int64_t count;
        if(!JS_IsArray(list.v) || JS_GetLength(ctx,list.v,&count)<0 || count>8192) {
            JS_ThrowRangeError(ctx,"invalid widget drawing list");
            return false;
        }
        for(int i=0;i<count;++i) {
            Value run(ctx,JS_GetPropertyUint32(ctx,list.v,i));
            if(JS_IsException(run.v)) return false;
            int32_t a[6];
            const int size=lines?4:6;
            for(int j=0;j<size;++j) {
                Value v(ctx,JS_GetPropertyUint32(ctx,run.v,j));
                if(JS_IsException(v.v) || JS_ToInt32(ctx,&a[j],v.v)) return false;
                if(j<size-1 && (a[j]<-32768 || a[j]>32767)) {
                    JS_ThrowRangeError(ctx,"invalid widget coordinate");
                    return false;
                }
            }
            if(!lines) {
                nsh_rect(a[0],a[1],a[2],a[3],a[4],a[5]);
                continue;
            }
            Value line(ctx,JS_GetPropertyUint32(ctx,run.v,4));
            if(JS_IsException(line.v)) return false;
            size_t len;
            const char *s=JS_ToCStringLen(ctx,&len,line.v);
            if(!s) return false;
            if(len>4096 || a[2]<1 || a[2]>128) {
                JS_FreeCString(ctx,s);
                JS_ThrowRangeError(ctx,"invalid widget text run");
                return false;
            }
            nsh_text(a[0],a[1],a[2],a[3],s);
            JS_FreeCString(ctx,s);
        }
        return true;
    }

    void draw() {
        nsh_clip(clip.x,clip.y,clip.w,clip.h);
        if(!runs("rects",false)) return;
        Value fn(ctx,JS_GetPropertyStr(ctx,spec,"custom"));
        if(JS_IsException(fn.v)) return;
        if(JS_IsFunction(ctx,fn.v)) {
            Value ret(ctx,JS_Call(ctx,fn.v,JS_UNDEFINED,0,nullptr));
            if(JS_IsException(ret.v)) return;
            nsh_clip(clip.x,clip.y,clip.w,clip.h);
        }
        ok=runs("lines",true);
    }
};

// The protected repaint hook is called once per node in NSH paint order.
// Child controls are submitted separately; never repaint stale descendants.
class Surface: public Container {
public:
    Surface() { setType(FIXED); }
    void render(graph_t *g,XTheme *theme) { repaint(g,theme); }
};

struct Branch;
struct Tree {
    RootWidget root;
    Branch *top=nullptr;
    XTheme theme;
    Branch *nodes[MaxNodes]={};
    int count=0, mask=0, hit=-1, delta=0;
    unsigned created=0,reused=0,painted=0,events=0;
    bool building=false;
    Tree() { root.setType(Container::FIXED); }
    ~Tree() { root.clear(); }
};
Tree *windows[NSH_MAX_WINDOWS];
int current=0;
Tree *tree() { return windows[current]; }

// Container owns its children and has no detach operation. A branch's first
// child is its control. Following child branches are reused in sibling order.
struct Branch: Container {
    Tree *owner;
    Surface *surface=nullptr;
    Widget *control=nullptr;
    Branch *cursor=nullptr;
    Paint *paint=nullptr;
    grect_t bounds={},clip={};
    Kind kind=View;
    int flags=0,depth=0;
    Widget *first() { return children; }
    explicit Branch(Tree *t):owner(t) { setType(FIXED); }
    Branch *child() {
        Branch *b=cursor;
        if(!b) { b=new Branch(owner); add(b); }
        cursor=static_cast<Branch*>(b->getNext());
        return b;
    }
    void trim() {
        // Empty slots keep no descendant controls or application data.
        for(auto *p=cursor;p;p=static_cast<Branch*>(p->getNext())) {
            if(!p->control) break;
            p->clear();
            p->surface=nullptr;
            p->control=nullptr;
            p->cursor=nullptr;
        }
    }
    bool accepts(xevent_t *ev) {
        if(ev->type==XEVT_IM) return kind==Edit && getRoot()->getFocused()==control;
        int x=ev->value.mouse.x,y=ev->value.mouse.y;
        return (flags & owner->mask) && x>=clip.x && y>=clip.y &&
               x<clip.x+clip.w && y<clip.y+clip.h;
    }
};

class ScrollControl: public Scrollable {
    void updateScroller() override {}
    bool onScroll(int step,bool) override {
        int y=offset+step;
        if(y<0) y=0;
        if(y>limit) y=limit;
        if(y==offset) return false;
        offset=y;
        return true;
    }
public:
    int offset=0,limit=0;
};
class ListControl: public List {
    // Rows are child widgets with Taffy geometry, not uniform-height cells.
    // Use a pixel unit so List's native scroll range includes virtual spacers.
    void drawItem(graph_t*,XTheme*,int32_t,const grect_t&) override {}
    bool onScroll(int step,bool) override { return onScrollPixels(0,step); }
public:
    void range(int offset,int limit) {
        itemSize=1;
        itemNum=area.h+limit;
        itemStart=offset;
        pixelOffset=0;
    }
    int offset() const { return itemStart; }
};

template<class T> class Styled: public T {
    Branch *node;
public:
    explicit Styled(Branch *b):node(b) {}
    void onRepaint(graph_t*,XTheme*,const grect_t&) override {
        if(node->paint) node->paint->draw();
    }
    bool onEvent(xevent_t *ev) override {
        if(!node->accepts(ev)) return false;
        Tree *t=node->owner;
        if(ev->type==XEVT_IM) {
            if(!T::onEvent(ev)) return false;
        } else if(t->mask==Wheel) {
            if(node->kind==Scroll || node->kind==Rows)
                static_cast<Scrollable*>(node->control)->scroll(t->delta,false);
        } else if(ev->state==MOUSE_STATE_CLICK) {
            // The existing libx window owns XIM, not a second WidgetWin.
            if(node->kind==Push && !T::onMouse(ev)) return false;
            t->root.focus(this);
        }
        t->hit=this->getID();
        return true;
    }
};

Widget *create(Branch *b,Kind k) {
    switch(k) {
    case Caption: return new Styled<Label>(b);
    case Push: return new Styled<Button>(b);
    case Edit: return new Styled<EditLine>(b);
    case Scroll: return new Styled<ScrollControl>(b);
    case Rows: return new Styled<ListControl>(b);
    case Canvas: return new Styled<Blank>(b);
    default: return new Styled<Blank>(b);
    }
}

// No JS values survive a call. Reject recursive mutations from custom
// painters or property getters while the current native control is borrowed.
bool busy;
struct Guard {
    Guard() { busy=true; }
    ~Guard() { busy=false; }
};

JSValue begin(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    if(busy || argc!=2 || !nsh_shader_target()) return JS_ThrowTypeError(c,"invalid widget frame");
    Guard guard;
    int32_t w,h;
    if(JS_ToInt32(c,&w,a[0]) || JS_ToInt32(c,&h,a[1])) return JS_EXCEPTION;
    if(w<=0 || h<=0 || w>32767 || h>32767) return JS_ThrowRangeError(c,"invalid widget size");
    if(!tree()) {
        windows[current]=new Tree;
        tree()->top=new Branch(tree());
        tree()->root.add(tree()->top);
    }
    Tree *t=tree();
    t->root.setArea(0,0,w,h);
    t->top->setArea(0,0,w,h);
    t->top->bounds={0,0,w,h};
    t->top->cursor=static_cast<Branch*>(t->top->first());
    t->count=0;
    t->building=true;
    t->root.focus(nullptr);
    return JS_UNDEFINED;
}

JSValue node(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    Tree *t=tree();
    if(busy || !t || !t->building || argc!=14) return JS_ThrowTypeError(c,"invalid widget node");
    Guard guard;
    int32_t v[12]={};
    for(int i=0;i<12;++i) if(i!=2) {
        if(JS_ToInt32(c,&v[i],a[i])) return JS_EXCEPTION;
        if(v[i]<-1048576 || v[i]>1048576) return JS_ThrowRangeError(c,"widget bounds");
    }
    int id=v[0],parent=v[1];
    if(id!=t->count || id>=MaxNodes || parent < -1 || parent>=id)
        return JS_ThrowRangeError(c,"widget hierarchy");
    Branch *p=parent<0?t->top:t->nodes[parent];
    if(p->depth>=128) return JS_ThrowRangeError(c,"widget nesting");
    const char *type=JS_ToCString(c,a[2]);
    if(!type) return JS_EXCEPTION;
    Kind k=View;
    for(unsigned i=0;i<sizeof names/sizeof names[0];i++)
        if(!strcmp(names[i],type)) k=static_cast<Kind>(i);
    JS_FreeCString(c,type);
    int32_t offset=0,limit=0;
    if((k==Scroll || k==Rows) && JS_IsObject(a[13])) {
        Value pos(c,JS_GetPropertyStr(c,a[13],"offset"));
        Value max(c,JS_GetPropertyStr(c,a[13],"max"));
        if(JS_IsException(pos.v) || JS_IsException(max.v) ||
           JS_ToInt32(c,&offset,pos.v) || JS_ToInt32(c,&limit,max.v)) return JS_EXCEPTION;
        if(limit<0 || limit>100000000 || offset<0 || offset>limit)
            return JS_ThrowRangeError(c,"invalid scroll range");
    }
    Branch *b=p->child();
    t->nodes[id]=b;
    t->count++;
    b->depth=p->depth+1;
    if(!b->surface) {
        b->surface=new Surface;
        b->add(b->surface);
    }
    if(!b->control || b->kind!=k) {
        b->surface->clear();
        b->kind=k;
        b->control=create(b,k);
        b->surface->add(b->control);
        t->created++;
    } else t->reused++;
    b->cursor=static_cast<Branch*>(b->surface->getNext());
    b->flags=v[11];
    b->bounds={v[3],v[4],v[5],v[6]};
    b->clip={v[7],v[8],v[9],v[10]};
    b->setArea(v[3]-p->bounds.x,v[4]-p->bounds.y,v[5],v[6]);
    b->surface->setArea(0,0,v[5],v[6]);
    Widget *w=b->control;
    w->setID(id);
    w->setArea(0,0,v[5],v[6]);
    if(k==Scroll) {
        auto *sc=static_cast<ScrollControl*>(w);
        sc->offset=offset;
        sc->limit=limit;
    } else if(k==Rows) static_cast<ListControl*>(w)->range(offset,limit);
    if(k==Edit || k==Caption || k==Push) {
        const char *s=JS_IsString(a[12])?JS_ToCString(c,a[12]):"";
        if(!s) return JS_EXCEPTION;
        if(k==Edit) static_cast<EditLine*>(w)->setContent(s);
        else if(k==Caption) static_cast<Label*>(w)->setLabel(s);
        else w->setName(s);
        if(JS_IsString(a[12])) JS_FreeCString(c,s);
    }
    if(b->flags & Focus) t->root.focus(w);
    if(v[9]>0 && v[10]>0 && v[5]>0 && v[6]>0 && JS_IsObject(a[13])) {
        Paint paint={c,a[13],b->clip};
        b->paint=&paint;
        w->update();
        b->surface->render(nsh_shader_target(),&t->theme);
        b->paint=nullptr;
        if(!paint.ok) return JS_EXCEPTION;
        t->painted++;
    }
    return JS_UNDEFINED;
}

JSValue end(JSContext *c,JSValueConst,int,JSValueConst*) {
    Tree *t=tree();
    if(busy || !t || !t->building) return JS_ThrowTypeError(c,"no widget frame");
    for(int i=t->count-1;i>=0;--i) t->nodes[i]->trim();
    t->top->trim();
    t->building=false;
    return JS_UNDEFINED;
}

JSValue event(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    Tree *t=tree();
    if(busy || !t || t->building || argc!=4) return JS_NewInt32(c,-1);
    Guard guard;
    int32_t x,y,value;
    if(JS_ToInt32(c,&x,a[1]) || JS_ToInt32(c,&y,a[2]) || JS_ToInt32(c,&value,a[3]))
        return JS_EXCEPTION;
    const char *op=JS_ToCString(c,a[0]);
    if(!op) return JS_EXCEPTION;
    bool key=!strcmp(op,"key");
    t->mask=!strcmp(op,"press")?Press|Input:!strcmp(op,"scroll")?Wheel:!strcmp(op,"drag")?Drag:0;
    JS_FreeCString(c,op);
    xevent_t ev={};
    if(key) {
        if(x<0 || x>=t->count || t->nodes[x]->kind!=Edit) return JS_NewInt32(c,-1);
        t->root.focus(t->nodes[x]->control);
        ev.type=XEVT_IM;
        ev.state=XIM_STATE_PRESS;
        ev.value.im.value=value;
    } else {
        ev.type=XEVT_MOUSE;
        ev.state=MOUSE_STATE_CLICK;
        ev.value.mouse.x=x;
        ev.value.mouse.y=y;
        ev.value.mouse.button=MOUSE_BUTTON_LEFT;
        if(t->mask==Drag)
            ev.state=value==0?MOUSE_STATE_DOWN:value==1?MOUSE_STATE_DRAG:MOUSE_STATE_UP;
        if(t->mask==Wheel) {
            ev.state=MOUSE_STATE_MOVE;
            ev.value.mouse.button=value<0?MOUSE_BUTTON_SCROLL_UP:MOUSE_BUTTON_SCROLL_DOWN;
            if(value < -1048576 || value > 1048576) return JS_ThrowRangeError(c,"invalid wheel delta");
            t->delta=value;
        }
    }
    t->hit=-1;
    if(t->root.sendEvent(&ev)) ++t->events;
    else if(ev.type==XEVT_MOUSE && ev.state==MOUSE_STATE_CLICK) t->root.focus(nullptr);
    return JS_NewInt32(c,t->hit);
}

JSValue edit(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    Tree *t=tree();
    if(busy || !t || t->building || argc!=1) return JS_NULL;
    Guard guard;
    int32_t i;
    if(JS_ToInt32(c,&i,a[0])) return JS_EXCEPTION;
    if(i<0 || i>=t->count || t->nodes[i]->kind!=Edit) return JS_NULL;
    return JS_NewString(c,static_cast<EditLine*>(t->nodes[i]->control)->getContent().c_str());
}

JSValue scrollPosition(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    Tree *t=tree();
    if(busy || !t || t->building || argc!=1) return JS_NULL;
    Guard guard;
    int32_t i;
    if(JS_ToInt32(c,&i,a[0])) return JS_EXCEPTION;
    if(i<0 || i>=t->count) return JS_NULL;
    Branch *b=t->nodes[i];
    if(b->kind==Scroll) return JS_NewInt32(c,static_cast<ScrollControl*>(b->control)->offset);
    if(b->kind==Rows) return JS_NewInt32(c,static_cast<ListControl*>(b->control)->offset());
    return JS_NULL;
}

JSValue stats(JSContext *c,JSValueConst,int,JSValueConst*) {
    Tree *t=tree();
    unsigned total=0;
    for(auto *w:windows) if(w) ++total;
    JSValue obj=JS_NewObject(c);
    if(JS_IsException(obj)) return obj;
    JS_SetPropertyStr(c,obj,"windows",JS_NewUint32(c,total));
    JS_SetPropertyStr(c,obj,"live",JS_NewUint32(c,t?t->count:0));
    JS_SetPropertyStr(c,obj,"created",JS_NewUint32(c,t?t->created:0));
    JS_SetPropertyStr(c,obj,"reused",JS_NewUint32(c,t?t->reused:0));
    JS_SetPropertyStr(c,obj,"painted",JS_NewUint32(c,t?t->painted:0));
    JS_SetPropertyStr(c,obj,"events",JS_NewUint32(c,t?t->events:0));
    return obj;
}
}

extern "C" void widgets_window(int id,int action) {
    if(id<0 || id>=NSH_MAX_WINDOWS) {
        if(action==1) for(auto &w:windows) { delete w; w=nullptr; }
        current=0;
    } else if(action==1) {
        delete windows[id];
        windows[id]=nullptr;
        if(current==id) current=0;
    } else if(!action) current=id;
}

extern "C" void register_widgets(JSContext *c,JSValueConst global) {
    const struct { const char *name; JSCFunction *fn; int arity; } api[]={
        {"nativeXwinBegin",begin,2},{"nativeXwinNode",node,14},{"nativeXwinEnd",end,0},
        {"nativeXwinScroll",scrollPosition,1},{"nativeXwinEvent",event,4},{"nativeXwinEdit",edit,1},{"nativeXwinStats",stats,0}
    };
    for(const auto &e:api)
        JS_SetPropertyStr(c,global,e.name,JS_NewCFunction(c,e.fn,e.name,e.arity));
}
