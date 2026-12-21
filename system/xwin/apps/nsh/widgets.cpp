// Widget++ owns the native controls. Taffy supplies absolute client rectangles;
// only the placement of each FIXED container is relative to its parent.
#include <Widget/RootWidget.h>
#include <Widget/Style.h>
#include <Widget/Selector.h>
#include <Widget/Label.h>
#include <Widget/Button.h>
#include <Widget/EditLine.h>
#include <Widget/List.h>
#include <Widget/SwitchButton.h>
#include <Widget/Slider.h>
#include <Widget/Grid.h>
#include <Widget/Tree.h>
#include <Widget/Text.h>
#include <WidgetEx/Menu.h>
#include <quickjs.h>
#include <new>
#include <stdlib.h>
#include <string.h>
extern "C" {
#include "nsh.h"
graph_t *nsh_shader_target(void);
}

using namespace Ewok;
namespace {
enum Kind { View, Caption, Push, Edit, Scroll, Rows, Canvas,
            Toggle, Check, Range, Tiles, Outline, Entry, PopupPanel, Command, Paragraph,
            Web, Movie, Picture, Plot, Shader, KindCount };
const char *const names[] = {"View","Label","Button","EditLine","Scroll","List","Canvas",
    "SwitchButton","Checkbox","Slider","Grid","Tree","TreeItem","Menu","MenuItem","Text",
    "WebSurface","Video","Image","Plot","Shader"};
static_assert(sizeof names/sizeof names[0]==KindCount,"control names must match their kinds");
enum Flags { Press=1, Input=2, Wheel=4, Drag=8, Focus=16, Hover=32, Drop=64 };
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
    bool replay=false,ok=false;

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
                int64_t fields;
                if(JS_GetLength(ctx,run.v,&fields)<0)return false;
                if(fields==29) {
                    int32_t fx[29];
                    for(int j=6;j<29;++j) {
                        Value v(ctx,JS_GetPropertyUint32(ctx,run.v,j));
                        if(JS_IsException(v.v)||JS_ToInt32(ctx,&fx[j],v.v))return false;
                        if(j!=7&&j!=9&&j!=10&&j!=11&&j!=18&&j!=21 &&
                           (fx[j]<-32768||fx[j]>32767)) {
                            JS_ThrowRangeError(ctx,"invalid effect dimensions");
                            return false;
                        }
                    }
                    Style s{};
                    s.radius=a[4];s.background=a[5];s.hasBackground=true;
                    s.borderWidth=fx[6];s.borderColor=fx[7];s.hasBorderColor=true;
                    s.gradient=fx[8];s.from=fx[9];s.to=fx[10];s.via=fx[11];
                    s.hasFrom=s.hasTo=s.gradient>=0;s.hasVia=fx[12]!=0;s.stop=fx[13];
                    s.shadow=fx[14];s.shadowX=fx[15];s.shadowY=fx[16];s.shadowSpread=fx[17];
                    s.shadowColor=fx[18];s.hasShadowColor=true;s.insetShadow=fx[19]!=0;
                    s.animation=fx[20];s.rotate=fx[22];s.scale=fx[23];s.opacity=100;
                    s.translateX=fx[24];s.translateY=fx[25];s.skewX=fx[26];s.skewY=fx[27];s.duration=fx[28];
                    if(a[2]>0&&a[3]>0)
                        styleBox(nsh_shader_target(),{a[0],a[1],a[2],a[3]},s,s.sample((unsigned)fx[21],a[2],a[3]));
                    continue;
                }
                if(fields==8 || fields==9) {
                    // Gradient commands extend the numeric rect tuple. This
                    // keeps clipping, batching and dirty comparison identical.
                    Style style{};
                    style.opacity=100;
                    style.hasFrom=style.hasTo=true;
                    style.hasVia=fields==9;
                    style.from=(uint32_t)a[5];
                    Value to(ctx,JS_GetPropertyUint32(ctx,run.v,6));
                    if(JS_IsException(to.v) || JS_ToUint32(ctx,&style.to,to.v))return false;
                    Value direction(ctx,JS_GetPropertyUint32(ctx,run.v,7));
                    if(JS_IsException(direction.v) || JS_ToInt32(ctx,&style.gradient,direction.v))return false;
                    if(style.hasVia) {
                        Value via(ctx,JS_GetPropertyUint32(ctx,run.v,8));
                        if(JS_IsException(via.v) || JS_ToUint32(ctx,&style.via,via.v))return false;
                    }
                    if(style.gradient<0 || style.gradient>7) {
                        JS_ThrowRangeError(ctx,"invalid gradient direction");
                        return false;
                    }
                    if(a[2]>0 && a[3]>0)
                        styleGradient(nsh_shader_target(),{a[0],a[1],a[2],a[3]},a[4],style);
                    continue;
                }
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

    bool icon() {
        Value data(ctx,JS_GetPropertyStr(ctx,spec,"icon"));
        if(JS_IsException(data.v)) return false;
        if(JS_IsUndefined(data.v) || JS_IsNull(data.v)) return true;
        int32_t a[5];
        for(int i=0;i<5;i++) {
            Value v(ctx,JS_GetPropertyUint32(ctx,data.v,i));
            if(JS_IsException(v.v) || JS_ToInt32(ctx,a+i,v.v)) return false;
            if(i<4 && (a[i]<-32768 || a[i]>32767)) {
                JS_ThrowRangeError(ctx,"invalid widget icon");
                return false;
            }
        }
        Value path(ctx,JS_GetPropertyUint32(ctx,data.v,5));
        if(JS_IsException(path.v)) return false;
        size_t n;
        const char *src=JS_ToCStringLen(ctx,&n,path.v);
        if(!src) return false;
        if(n<=65536) nsh_icon(a[0],a[1],a[2],a[3],a[4],src);
        JS_FreeCString(ctx,src);
        if(n<=65536) return true;
        JS_ThrowRangeError(ctx,"icon too large");
        return false;
    }

    void draw() {
        nsh_clip(clip.x,clip.y,clip.w,clip.h);
        if(!runs("rects",false) || !icon()) return;
        Value fn(ctx,JS_GetPropertyStr(ctx,spec,"custom"));
        if(JS_IsException(fn.v)) return;
        if(JS_IsFunction(ctx,fn.v)) {
            if(replay) {
                JS_ThrowTypeError(ctx,"custom surfaces require immediate painting");
                return;
            }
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

struct Region {
    grect_t frame, rects[8];
    int count=0;

    static grect_t unite(grect_t a,grect_t b) {
        int r=a.x+a.w>b.x+b.w?a.x+a.w:b.x+b.w;
        int d=a.y+a.h>b.y+b.h?a.y+a.h:b.y+b.h;
        int x=a.x<b.x?a.x:b.x, y=a.y<b.y?a.y:b.y;
        return {x,y,r-x,d-y};
    }

    // Disjoint clips avoid blending translucent pixels twice. When full,
    // coalesce with the nearest rectangle instead of repainting the window.
    void add(grect_t r) {
        if(r.w<=0 || r.h<=0 || !grect_insect(&frame,&r)) return;
        for(;;) {
            int near=-1, cost=INT32_MAX;
            for(int j=0;j<count;j++) {
                grect_t both=unite(rects[j],r), intersect=r;
                if(grect_insect(&rects[j],&intersect)) { near=j; cost=-1; break; }
                int extra=both.w*both.h-rects[j].w*rects[j].h-r.w*r.h;
                if(extra<cost) { near=j; cost=extra; }
            }
            if(count<8 && cost>0) { rects[count++]=r; return; }
            r=unite(r,rects[near]);
            rects[near]=rects[--count];
        }
    }
};

// Each record holds a single immutable argument array. The interpreter stays
// alive until after all windows have released their records. Never retain a
// caller's graph pointer: its mapping is borrowed only during on_repaint.
// Cache only layers *below* the first moving item in each dirty rectangle.
// Save pixels, never the borrowed xwin surface. Higher layers (even static
// text and transparent siblings) must still composite over the new frame.
struct Underlay {
    grect_t rect={};
    int cut=-1;
    uint32_t *pixels=nullptr;
    void clear() {
        free(pixels);
        pixels=nullptr;
        cut=-1;
    }
    ~Underlay() { clear(); }
    void copy(graph_t *g,bool restore) {
        for(int y=0;y<rect.h;y++) {
            uint32_t *screen=g->buffer+(rect.y+y)*g->w+rect.x;
            uint32_t *row=pixels+y*rect.w;
            if(restore) memcpy(screen,row,rect.w*sizeof(*row));
            else memcpy(row,screen,rect.w*sizeof(*row));
        }
    }
    bool restore(graph_t *g,grect_t r,int first) {
        if(!pixels) return false;
        if(first!=cut || r.x!=rect.x || r.y!=rect.y || r.w!=rect.w || r.h!=rect.h) {
            clear();
            return false;
        }
        copy(g,true);
        return true;
    }
    void save(graph_t *g,grect_t r,int first) {
        // At most eight 256 KiB tiles per window. Larger regions still
        // use the ordinary replay path, as does allocation failure.
        if(first<=0 || (uint64_t)r.w*r.h>65536) return;
        pixels=(uint32_t*)malloc(r.w*r.h*sizeof(*pixels));
        if(!pixels)return;
        rect=r;
        cut=first;
        copy(g,false);
    }
};
struct Cache {
    Underlay layers[8];
    void invalidateLayers() { for(auto &layer:layers)layer.clear(); }
    struct Record {
        bool moving=false;
        JSValue row=JS_UNDEFINED;
        int parent=-1;
        grect_t clip={};
    };
    JSContext *ctx;
    Record records[MaxNodes];
    int count=0,workspace=-1,w=0,h=0;
    bool valid=false;
    explicit Cache(JSContext *c):ctx(c) {}
    void truncate(int n) {
        while(count>n) {
            Record &r=records[--count];
            JS_FreeValue(ctx,r.row);
            r=Record{};
        }
    }
    ~Cache() { truncate(0); }
};

struct Branch;
struct WidgetTree {
    Cache *cache=nullptr;
    uint64_t batchFrames=0,fullFrames=0,partialFrames=0,skippedFrames=0;
    uint64_t submitted=0,retained=0,dirtyPixels=0,damageCalls=0;
    RootWidget root;
    Branch *top=nullptr;
    XTheme theme;
    Branch *nodes[MaxNodes]={};
    int count=0, mask=0, hit=-1, delta=0;
    unsigned created=0,reused=0,painted=0,events=0;
    struct Totals { unsigned live=0,painted=0,events=0; };
    Totals types[KindCount];
    bool building=false, complete=true;
    WidgetTree() { root.setType(Container::FIXED); }
    ~WidgetTree() { delete cache; root.clear(); }
};
WidgetTree *windows[NSH_MAX_WINDOWS];
int current=0;
WidgetTree *tree() { return windows[current]; }

// Container owns its children and has no detach operation. A branch's first
// child is its control. Following child branches are reused in sibling order.
struct Branch: Container {
    WidgetTree *owner;
    Surface *surface=nullptr;
    Widget *control=nullptr;
    Branch *cursor=nullptr;
    Paint *paint=nullptr;
    grect_t bounds={},clip={};
    Kind kind=View;
    int flags=0,depth=0;
    Widget *first() { return children; }
    explicit Branch(WidgetTree *t):owner(t) { setType(FIXED); }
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
        // Sliders retain capture across the track edge. Ordinary drags
        // deliberately target the drop zone instead of the source on release.
        if(owner->mask==Drop && getRoot()->getDraged())
            return kind==Range && getRoot()->getDraged()==control;
        int x=ev->value.mouse.x,y=ev->value.mouse.y;
        return x>=bounds.x && y>=bounds.y && x<bounds.x+bounds.w && y<bounds.y+bounds.h &&
               (flags & owner->mask) && x>=clip.x && y>=clip.y &&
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

class GridControl: public Grid {
    void drawItem(graph_t*,XTheme*,int32_t,const grect_t&) override {}
    bool onScroll(int step,bool) override { return onScrollPixels(0,step); }
public:
    void range(int offset,int limit,unsigned columns) {
        // Same pixel unit as List. Taffy owns the variable cell geometries.
        cols=columns;
        itemH=1;
        itemNum=(area.h+limit)*cols;
        itemStart=offset*cols;
        pixelOffset=0;
    }
    int offset() const { return itemStart/(int)cols; }
};

class RangeControl: public Slider {
public:
    // The NSH thumb is centered on the endpoints (the Widget++ default
    // reserves a square at the end). Use the full track as the position range.
    void sync(double value) {
        setRange(area.w>0 ? area.w+1 : 1);
        setPos((uint32_t)(value*area.w+0.5));
    }
    double fraction() const { return area.w>0 ? (double)pos/area.w : 0; }
    bool onMouse(xevent_t *ev) override {
        if(ev->state==MOUSE_STATE_DOWN) {
            getRoot()->drag(this);
            return true;
        }
        int x=getInsidePos(ev->value.mouse.x,ev->value.mouse.y).x;
        setPos(x<0 ? 0 : x>area.w ? area.w : x);
        if(ev->state==MOUSE_STATE_UP) getRoot()->drag(nullptr);
        return true;
    }
};

class OutlineNode: public TreeNode {
public:
    bool branch=false;
    Paint *paint=nullptr;
    void draw(graph_t*, XTheme*,const grect_t&,bool) override {
        if(paint) paint->draw();
    }
};

class OutlineControl: public Ewok::Tree {
    OutlineNode *last=nullptr;
    int limit=0;
    bool onScroll(int step,bool) override {
        int next=pixelOffset+step;
        if(next<0) next=0;
        if(next>limit) next=limit;
        if(next==pixelOffset) return false;
        pixelOffset=next;
        return true;
    }
public:
    void start(int y,int max) {
        clear();
        last=nullptr;
        pixelOffset=y;
        limit=max;
    }
    int offset() const { return pixelOffset; }
    OutlineNode *append(int depth,bool branch,bool expanded,bool selected) {
        TreeNode *parent=last;
        while(parent && parent!=rootNode && (int)parent->depth>=depth)
            parent=parent->parent;
        if(depth && (!parent || parent==rootNode || (int)parent->depth+1!=depth)) return nullptr;
        last=new OutlineNode;
        last->expanded=expanded;
        last->branch=branch;
        addNode(parent,last);
        if(selected) select(last);
        return last;
    }
};

class EntryControl: public Button {
public:
    OutlineControl *outline=nullptr;
    OutlineNode *item=nullptr;
    bool onMouse(xevent_t *ev) override {
        if(!item || !Button::onMouse(ev)) return false;
        if(item->branch) outline->toggle(item);
        outline->select(item);
        return true;
    }
};

// Inline menus live in the current NSH window. WidgetEx::Menu is a separate
// popup window; use its MenuItem model and a List for selection here.
class MenuPanel: public ListControl {
public:
    void beginItems() { itemNum=0; itemSelected=-1; }
    int append() { return itemNum++; }
};
class MenuButton: public Button {
public:
    MenuItem item;
    MenuPanel *panel=nullptr;
    int index=-1;
    bool onMouse(xevent_t *ev) override {
        if(!Button::onMouse(ev)) return false;
        if(panel) panel->select(index);
        return true;
    }
};

template<class T> class Styled: public T {
    Branch *node;
public:
    explicit Styled(Branch *b):node(b) {}
    void onRepaint(graph_t *g,XTheme *theme,const grect_t& r) override {
        if(!node->paint) return;
        if(node->kind==Entry) {
            auto *row=static_cast<EntryControl*>(node->control);
            row->item->paint=node->paint;
            row->item->draw(g,theme,r,row->outline->getSelected()==row->item);
            row->item->paint=nullptr;
        } else node->paint->draw();
    }
    bool onEvent(xevent_t *ev) override {
        if(!node->accepts(ev)) return false;
        WidgetTree *t=node->owner;
        if(ev->type==XEVT_IM) {
            if(!T::onEvent(ev)) return false;
        } else if(t->mask==Wheel) {
            if(node->kind==Scroll || node->kind==Rows || node->kind==Tiles || node->kind==Outline)
                static_cast<Scrollable*>(node->control)->scroll(t->delta,false);
        } else if(node->kind==Range && t->mask!=Hover) {
            if(!T::onMouse(ev)) return false;
        } else if(ev->state==MOUSE_STATE_CLICK) {
            // The existing libx window owns XIM, not a second WidgetWin.
            if((node->kind==Push || node->kind==Check || node->kind==Toggle ||
                node->kind==Command || node->kind==Entry) && !T::onMouse(ev)) return false;
            t->root.focus(this);
        }
        t->types[node->kind].events++;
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
    case Toggle:
    case Check: return new Styled<SwitchButton>(b);
    case Range: return new Styled<RangeControl>(b);
    case Tiles: return new Styled<GridControl>(b);
    case Outline: return new Styled<OutlineControl>(b);
    case Entry: return new Styled<EntryControl>(b);
    case PopupPanel: return new Styled<MenuPanel>(b);
    case Command: return new Styled<MenuButton>(b);
    case Paragraph: return new Styled<Ewok::Text>(b);
    // Special surfaces retain their own media, web and shader engines.
    case Canvas: case Web: case Movie: case Picture: case Plot: case Shader:
        return new Styled<Blank>(b);
    default: return new Styled<Blank>(b);
    }
}

// Reject recursive mutations from custom
// painters or property getters while the current native control is borrowed.
bool busy;
struct Guard {
    Guard() { busy=true; }
    ~Guard() { busy=false; }
};

JSValue startFrame(JSContext *c,JSValueConst *a) {
    int32_t w,h;
    if(JS_ToInt32(c,&w,a[0]) || JS_ToInt32(c,&h,a[1])) return JS_EXCEPTION;
    if(w<=0 || h<=0 || w>32767 || h>32767) return JS_ThrowRangeError(c,"invalid widget size");
    if(!tree()) {
        windows[current]=new WidgetTree;
        tree()->top=new Branch(tree());
        tree()->root.add(tree()->top);
    }
    WidgetTree *t=tree();
    t->root.setArea(0,0,w,h);
    t->top->setArea(0,0,w,h);
    t->top->bounds={0,0,w,h};
    t->top->cursor=static_cast<Branch*>(t->top->first());
    for(auto &totals:t->types) totals.live=0;
    t->count=0;
    t->building=true;
    t->complete=true;
    t->root.focus(nullptr);
    return JS_UNDEFINED;
}

JSValue begin(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    if(busy || argc!=2 || !nsh_shader_target()) return JS_ThrowTypeError(c,"invalid widget frame");
    Guard guard;
    if(tree()) { delete tree()->cache; tree()->cache=nullptr; }
    return startFrame(c,a);
}

bool render(JSContext *c,Branch *b,JSValueConst spec,grect_t clip) {
    if(!JS_IsObject(spec) || b->bounds.w<=0 || b->bounds.h<=0 ||
       clip.w<=0 || clip.h<=0) return true;
    Paint paint={c,spec,clip,b->owner->cache!=nullptr};
    b->paint=&paint;
    b->control->update();
    b->surface->render(nsh_shader_target(),&b->owner->theme);
    b->paint=nullptr;
    if(!paint.ok) return false;
    b->owner->painted++;
    b->owner->types[b->kind].painted++;
    return true;
}

JSValue bindNode(JSContext *c,int argc,JSValueConst *a,bool immediate) {
    WidgetTree *t=tree();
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
    if((k==Scroll || k==Rows || k==Tiles || k==Outline) && JS_IsObject(a[13])) {
        Value pos(c,JS_GetPropertyStr(c,a[13],"offset"));
        Value max(c,JS_GetPropertyStr(c,a[13],"max"));
        if(JS_IsException(pos.v) || JS_IsException(max.v) ||
           JS_ToInt32(c,&offset,pos.v) || JS_ToInt32(c,&limit,max.v)) return JS_EXCEPTION;
        if(limit<0 || limit>(k==Tiles?60000000:100000000) || offset<0 || offset>limit)
            return JS_ThrowRangeError(c,"invalid scroll range");
    }
    // A getter or painter may throw after a tree ancestor cleared its
    // previous item model. Never dispatch into a partially rebound frame.
    t->complete=false;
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
    ++t->types[k].live;
    b->flags=v[11];
    if(argc==14 && (b->flags&Drag)) b->flags|=Drop;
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
    JSValueConst meta=argc==15?a[14]:JS_UNDEFINED;
    auto field=[&](const char *key,double &out) {
        if(!JS_IsObject(meta)) return true;
        Value property(c,JS_GetPropertyStr(c,meta,key));
        return !JS_IsException(property.v) && (JS_IsUndefined(property.v) ||
            JS_ToFloat64(c,&out,property.v)==0);
    };
    if(k==Toggle || k==Check) {
        double checked=0;
        if(!field("checked",checked)) return JS_EXCEPTION;
        static_cast<SwitchButton*>(w)->setOn(checked!=0);
    } else if(k==Range) {
        double value=0;
        if(!field("value",value)) return JS_EXCEPTION;
        static_cast<RangeControl*>(w)->sync(value>=0 && value<=1 ? value : 0);
    } else if(k==Tiles) {
        double columns=1;
        if(!field("columns",columns)) return JS_EXCEPTION;
        static_cast<GridControl*>(w)->range(offset,limit,columns>=1 && columns<=32 ? columns : 1);
    } else if(k==Outline) {
        static_cast<OutlineControl*>(w)->start(offset,limit);
    } else if(k==Entry) {
        double depth=0,branch=0,expanded=0,selected=0;
        if(!field("depth",depth) || !field("branch",branch) || !field("expanded",expanded) ||
           !field("selected",selected)) return JS_EXCEPTION;
        if(p->kind!=Outline || !(depth>=0 && depth<128))
            return JS_ThrowRangeError(c,"invalid tree item");
        auto *row=static_cast<EntryControl*>(w);
        row->outline=static_cast<OutlineControl*>(p->control);
        row->item=row->outline->append(depth,branch,expanded,selected);
        if(!row->item) return JS_ThrowRangeError(c,"invalid tree depth");
    } else if(k==PopupPanel) static_cast<MenuPanel*>(w)->beginItems();
    else if(k==Command) {
        auto *button=static_cast<MenuButton*>(w);
        button->item.id=id;
        button->panel=p->kind==PopupPanel ? static_cast<MenuPanel*>(p->control) : nullptr;
        if(button->panel) button->index=button->panel->append();
    }
    if(k==Edit || k==Caption || k==Push || k==Command || k==Paragraph || k==Entry) {
        const char *s=JS_IsString(a[12])?JS_ToCString(c,a[12]):"";
        if(!s) return JS_EXCEPTION;
        if(strlen(s)>65536) {
            JS_FreeCString(c,s);
            return JS_ThrowRangeError(c,"widget content too large");
        }
        if(k==Edit) static_cast<EditLine*>(w)->setContent(s);
        else if(k==Caption) static_cast<Label*>(w)->setLabel(s);
        else if(k==Paragraph) static_cast<Ewok::Text*>(w)->setContent(s,strlen(s));
        else if(k==Command) static_cast<MenuButton*>(w)->item.title=s;
        else w->setName(s);
        if(JS_IsString(a[12])) JS_FreeCString(c,s);
    }
    if(b->flags & Focus) t->root.focus(w);
    if(immediate && !render(c,b,a[13],b->clip)) return JS_EXCEPTION;
    t->complete=true;
    return JS_UNDEFINED;
}

JSValue node(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    WidgetTree *t=tree();
    if(busy || !t || !t->building || !t->complete || (argc!=14 && argc!=15)) return JS_ThrowTypeError(c,"invalid widget node");
    Guard guard;
    return bindNode(c,argc,a,true);
}

void finishFrame(WidgetTree *t) {
    for(int i=t->count-1;i>=0;--i) t->nodes[i]->trim();
    t->top->trim();
    t->building=false;
}

JSValue end(JSContext *c,JSValueConst,int,JSValueConst*) {
    WidgetTree *t=tree();
    if(busy || !t || !t->building || !t->complete) return JS_ThrowTypeError(c,"no complete widget frame");
    finishFrame(t);
    return JS_UNDEFINED;
}

bool reuseNode(WidgetTree *t,Cache::Record &r,int id) {
    if(r.parent>=id || r.parent < -1) return false;
    Branch *p=r.parent<0?t->top:t->nodes[r.parent];
    Branch *b=p->cursor;
    if(!b || !b->control || b->control->getID()!=(unsigned)id) return false;
    // A menu/tree rebinds its ordered model each frame. A controlled input
    // may have rejected the last native edit, so resync stateful controls.
    if(b->kind!=View && b->kind!=Caption && b->kind!=Push && b->kind!=Canvas &&
       b->kind!=Picture && b->kind!=Paragraph) return false;
    if(p->depth>=128) return false;
    p->child();
    b->cursor=static_cast<Branch*>(b->surface->getNext());
    b->depth=p->depth+1;
    b->setArea(b->bounds.x-p->bounds.x,b->bounds.y-p->bounds.y,b->bounds.w,b->bounds.h);
    t->nodes[t->count++]=b;
    if(b->flags & Focus) t->root.focus(b->control);
    ++t->types[b->kind].live;
    ++t->reused;
    return true;
}

bool bindRecord(JSContext *c,Cache::Record &record,int id) {
    int64_t n;
    if(!JS_IsArray(record.row) || JS_GetLength(c,record.row,&n)<0 || (n!=14 && n!=15)) {
        JS_ThrowTypeError(c,"invalid widget record");
        return false;
    }
    JSValue args[15];
    int i=0;
    for(;i<n;i++) {
        args[i]=JS_GetPropertyUint32(c,record.row,i);
        if(JS_IsException(args[i])) break;
    }
    bool ok=i==n && !JS_IsException(bindNode(c,n,args,false));
    if(ok) {
        Branch *b=tree()->nodes[id];
        record.parent=b->getFather()==tree()->top ? -1 :
            (int)static_cast<Branch*>(b->getFather())->control->getID();
        record.clip=b->clip;
    }
    while(i>0) JS_FreeValue(c,args[--i]);
    return ok;
}

// Batch mode requires replayable drawing data. Custom painters, web/video
// surfaces and shader passes use the synchronous begin/node/end path.
JSValue batch(JSContext *c,JSValueConst,int argc,JSValueConst *args) {
    graph_t *g=nsh_shader_target();
    if(busy || !g || (argc!=4 && argc!=5) || !JS_IsArray(args[2]))
        return JS_ThrowTypeError(c,"invalid widget batch");
    Guard guard;
    int64_t count;
    if(JS_GetLength(c,args[2],&count)<0 || count>MaxNodes)
        return JS_ThrowRangeError(c,"too many widgets");
    bool full=JS_IsNull(args[3]);
    if(!full && (!tree() || !tree()->cache || !tree()->cache->valid)) return JS_FALSE;
    if(JS_IsException(startFrame(c,args))) return JS_EXCEPTION;
    WidgetTree *t=tree();
    if(!t->cache) t->cache=new (std::nothrow) Cache(c);
    if(!t->cache) return JS_ThrowOutOfMemory(c);
    Cache &cache=*t->cache;
    cache.valid=false;
    int ws=nsh_workspace_id();
    Region damage={{0,0,g->w,g->h},{}};
    if(t->top->bounds.w!=g->w || t->top->bounds.h!=g->h)
        return JS_ThrowRangeError(c,"widget size mismatch");
    bool reset=full || ws<0 || cache.workspace!=ws || cache.w!=g->w || cache.h!=g->h;
    if(reset) damage.add(damage.frame);
    else {
        int64_t extra;
        if(!JS_IsArray(args[3]) || JS_GetLength(c,args[3],&extra)<0 || extra>256)
            return JS_ThrowTypeError(c,"invalid widget damage");
        for(int i=0;i<extra;i++) {
            Value rect(c,JS_GetPropertyUint32(c,args[3],i));
            if(JS_IsException(rect.v)) return JS_EXCEPTION;
            int32_t a[4];
            for(int j=0;j<4;j++) {
                Value value(c,JS_GetPropertyUint32(c,rect.v,j));
                if(JS_IsException(value.v) || JS_ToInt32(c,&a[j],value.v)) return JS_EXCEPTION;
                if(a[j]<-1048576 || a[j]>1048576)
                    return JS_ThrowRangeError(c,"invalid damage bounds");
            }
            damage.add({a[0],a[1],a[2],a[3]});
        }
    }
    bool motion=argc==5 && JS_IsBool(args[4]) && JS_ToBool(c,args[4]) &&
                !reset && count==cache.count;
    bool invalidate=!motion;
    int changed=0;
    for(int i=0;i<count;i++) {
        Value input(c,JS_GetPropertyUint32(c,args[2],i));
        if(JS_IsException(input.v)) return JS_EXCEPTION;
        Cache::Record &record=cache.records[i];
        bool moving=motion && !JS_IsNull(input.v);
        if(moving!=record.moving)invalidate=true;
        record.moving=moving;
        if(JS_IsNull(input.v)) {
            if(full || i>=cache.count) return JS_FALSE;
            if(!reuseNode(t,record,i) && !bindRecord(c,record,i)) return JS_EXCEPTION;
        } else {
            if(i<cache.count) {
                if(!reset) damage.add(record.clip);
                JS_FreeValue(c,record.row);
            } else cache.count++;
            record.row=JS_DupValue(c,input.v);
            if(!bindRecord(c,record,i)) return JS_EXCEPTION;
            if(!reset) damage.add(record.clip);
            changed++;
        }
    }
    if(!reset) for(int i=count;i<cache.count;i++) damage.add(cache.records[i].clip);
    cache.truncate(count);
    if(invalidate)cache.invalidateLayers();
    // Invalidate old pixels first, then composite every intersecting layer
    // back to front (including unchanged siblings and transparent overlays).
    uint64_t pixels=0;
    for(int d=0;d<damage.count;d++) {
        grect_t r=damage.rects[d];
        pixels+=(uint64_t)r.w*r.h;
        graph_unset_clip(g);
        Underlay &layer=cache.layers[d];
        int cut=-1;
        if(motion) {
            for(int i=0;i<count;i++) {
                if(!cache.records[i].moving)continue;
                grect_t clip=cache.records[i].clip;
                if(clip.w>0 && clip.h>0 && grect_insect(&r,&clip)) { cut=i; break; }
            }
        }
        bool restored=motion && layer.restore(g,r,cut);
        if(!restored)graph_set(g,r.x,r.y,r.w,r.h,0);
        for(int i=restored?cut:0;i<count;i++) {
            if(i==cut && !restored)layer.save(g,r,cut);
            grect_t clip=cache.records[i].clip;
            if(clip.w<=0 || clip.h<=0 || !grect_insect(&r,&clip)) continue;
            Value spec(c,JS_GetPropertyUint32(c,cache.records[i].row,13));
            if(JS_IsException(spec.v) || !render(c,t->nodes[i],spec.v,clip)) return JS_EXCEPTION;
        }
    }
    finishFrame(t);
    cache.workspace=ws;
    cache.w=g->w;
    cache.h=g->h;
    cache.valid=true;
    ++t->batchFrames;
    t->submitted+=changed;
    t->retained+=count-changed;
    t->dirtyPixels+=pixels;
    if(pixels==(uint64_t)g->w*g->h) {
        ++t->fullFrames;
        nsh_damage(nullptr);
    } else if(!pixels) {
        ++t->skippedFrames;
        // libx still presents when on_repaint returns. An empty rectangle
        // means full damage, so stage its minimum conservative update.
        grect_t minimal={0,0,1,1};
        nsh_damage(&minimal);
    } else {
        ++t->partialFrames;
        grect_t bounds=damage.rects[0];
        for(int i=1;i<damage.count;i++) bounds=Region::unite(bounds,damage.rects[i]);
        nsh_damage(&bounds);
    }
    ++t->damageCalls;
    return JS_TRUE;
}

JSValue event(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    WidgetTree *t=tree();
    if(busy || !t || t->building || argc!=4) return JS_NewInt32(c,-1);
    Guard guard;
    int32_t x,y,value;
    if(JS_ToInt32(c,&x,a[1]) || JS_ToInt32(c,&y,a[2]) || JS_ToInt32(c,&value,a[3]))
        return JS_EXCEPTION;
    if(x < -1048576 || x > 1048576 || y < -1048576 || y > 1048576)
        return JS_NewInt32(c,-1);
    const char *op=JS_ToCString(c,a[0]);
    if(!op) return JS_EXCEPTION;
    bool key=!strcmp(op,"key");
    t->mask=!strcmp(op,"press")?Press|Input:!strcmp(op,"scroll")?Wheel:!strcmp(op,"drag")?(value==0?Drag:Drop):
        !strcmp(op,"hover")?Hover:0;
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
        if(t->mask==Hover) ev.state=MOUSE_STATE_MOVE;
        if(t->mask==Drag) t->root.drag(nullptr);
        if(t->mask==Drag || t->mask==Drop)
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
    if(t->mask==Drop && value==2) t->root.drag(nullptr);
    return JS_NewInt32(c,t->hit);
}

JSValue edit(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    WidgetTree *t=tree();
    if(busy || !t || t->building || argc!=1) return JS_NULL;
    Guard guard;
    int32_t i;
    if(JS_ToInt32(c,&i,a[0])) return JS_EXCEPTION;
    if(i<0 || i>=t->count || t->nodes[i]->kind!=Edit) return JS_NULL;
    return JS_NewString(c,static_cast<EditLine*>(t->nodes[i]->control)->getContent().c_str());
}

JSValue scrollPosition(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    WidgetTree *t=tree();
    if(busy || !t || t->building || argc!=1) return JS_NULL;
    Guard guard;
    int32_t i;
    if(JS_ToInt32(c,&i,a[0])) return JS_EXCEPTION;
    if(i<0 || i>=t->count) return JS_NULL;
    Branch *b=t->nodes[i];
    if(b->kind==Scroll) return JS_NewInt32(c,static_cast<ScrollControl*>(b->control)->offset);
    if(b->kind==Tiles) return JS_NewInt32(c,static_cast<GridControl*>(b->control)->offset());
    if(b->kind==Outline) return JS_NewInt32(c,static_cast<OutlineControl*>(b->control)->offset());
    if(b->kind==Rows) return JS_NewInt32(c,static_cast<ListControl*>(b->control)->offset());
    return JS_NULL;
}

JSValue controlValue(JSContext *c,JSValueConst,int argc,JSValueConst *a) {
    WidgetTree *t=tree();
    if(busy || !t || t->building || argc!=1) return JS_NULL;
    Guard guard;
    int32_t i;
    if(JS_ToInt32(c,&i,a[0])) return JS_EXCEPTION;
    if(i<0 || i>=t->count) return JS_NULL;
    Branch *b=t->nodes[i];
    if(b->kind==Toggle || b->kind==Check)
        return JS_NewBool(c,static_cast<SwitchButton*>(b->control)->isOn());
    if(b->kind==Range) return JS_NewFloat64(c,static_cast<RangeControl*>(b->control)->fraction());
    if(b->kind==Entry) return JS_NewBool(c,static_cast<EntryControl*>(b->control)->item->expanded);
    return JS_NULL;
}

// Scope all borrowed JS strings to one selector query. No JS pointers survive
// matching and the native parser sees only a bounded, acyclic ancestry chain.
struct SelectorPool {
    JSContext* c;
    const char **strings;
    int capacity;
    int used=0;
    ~SelectorPool(){
        while(used)JS_FreeCString(c,strings[--used]);
        delete[] strings;
    }
    const char* string(JSValueConst row,int i) {
        if(used==capacity)return nullptr;
        Value v(c,JS_GetPropertyUint32(c,row,i));
        if(!JS_IsString(v.v))return nullptr;
        const char *s=JS_ToCString(c,v.v);
        if(s)strings[used++]=s;
        return s;
    }
};
struct Attribute {const char *key,*value;};
const char* attribute(const StyleElement *e,const char *key) {
    auto a=static_cast<const Attribute*>(e->data);
    for(;a && a->key;++a)if(!strcmp(key,a->key))return a->value;
    return nullptr;
}
template<class T> struct Owned {
    T* data;
    Owned(int n):data(new(std::nothrow) T[n]{}){}
    ~Owned(){delete[] data;}
};
JSValue selectClasses(JSContext *c,JSValueConst,int argc,JSValueConst *args) {
    int64_t nr=0,n=0;
    auto bad=[&](){return JS_ThrowRangeError(c,"invalid or oversized selector context");};
    if(argc!=2 || JS_GetLength(c,args[0],&nr)<0 || JS_GetLength(c,args[1],&n)<0 ||
       nr<0||nr>128||n<1||n>MaxNodes)return bad();
    Owned<StyleRule> rules(nr+1);
    Owned<StyleElement> elements(n);
    const int attrLimit=n*8+64, capacity=nr*2+n*3+attrLimit*2;
    Owned<Attribute> attrs(attrLimit);
    SelectorPool pool{c,new(std::nothrow) const char*[capacity],capacity};
    if(!rules.data||!elements.data||!attrs.data||!pool.strings)return JS_ThrowOutOfMemory(c);
    size_t bytes=1;
    for(int i=0;i<nr;++i){
        Value row(c,JS_GetPropertyUint32(c,args[0],i));
        auto &r=rules.data[i];
        if(JS_IsException(row.v)||!(r.selector=pool.string(row.v,0))||
           !(r.classes=pool.string(row.v,1)))return bad();
        bytes+=strlen(r.classes)+1;
    }
    int used=0;
    for(int i=0;i<n;++i){
        Value row(c,JS_GetPropertyUint32(c,args[1],i));
        auto &e=elements.data[i];
        if(JS_IsException(row.v)||!(e.type=pool.string(row.v,0))||
           !(e.id=pool.string(row.v,1))||!(e.classes=pool.string(row.v,2)))return bad();
        int32_t a[5];
        for(int j=0;j<5;j++) {
            Value v(c,JS_GetPropertyUint32(c,row.v,j+3));
            if(JS_IsException(v.v)||JS_ToInt32(c,a+j,v.v))return JS_EXCEPTION;
        }
        if(a[3]>=i||a[4]>=i)return bad();
        e.state=a[0];e.index=a[1];e.count=a[2];
        if(a[3]>=0)e.parent=elements.data+a[3];
        if(a[4]>=0)e.previous=elements.data+a[4];
        Value list(c,JS_GetPropertyUint32(c,row.v,8));
        if(JS_IsNull(list.v))continue;
        int64_t count=0;
        if(JS_IsException(list.v)||JS_GetLength(c,list.v,&count)<0||count<0||count>=n*8+64-used)return bad();
        e.attribute=attribute;
        e.data=attrs.data+used;
        for(int j=0;j<count;j++){
            Value pair(c,JS_GetPropertyUint32(c,list.v,j));
            auto &at=attrs.data[used++];
            if(JS_IsException(pair.v)||!(at.key=pool.string(pair.v,0))||
               !(at.value=pool.string(pair.v,1)))return bad();
        }
        ++used;
    }
    StyleSheet sheet{rules.data,(unsigned)nr};
    bytes+=strlen(elements.data[n-1].classes);
    if(bytes>16385)bytes=16385;
    Owned<char> out(bytes);
    if(!out.data)return JS_ThrowOutOfMemory(c);
    if(!sheet.collect(elements.data[n-1],out.data,bytes))return bad();
    return JS_NewString(c,out.data);
}

// Resolve class tokens once in Widget++. The runtime caches the resulting
// sparse properties and merges explicit TSX styles before measuring text.
JSValue widgetStyle(JSContext *c,JSValueConst,int argc,JSValueConst *args) {
    int state,width;
    if(argc!=3 || !JS_IsString(args[0]))return JS_ThrowTypeError(c,"invalid class");
    if(JS_ToInt32(c,&state,args[1]) || JS_ToInt32(c,&width,args[2]))return JS_EXCEPTION;
    size_t len;
    const char *tokens=JS_ToCStringLen(c,&len,args[0]);
    if(!tokens)return JS_EXCEPTION;
    if(len>16384 || strlen(tokens)!=len) {
        JS_FreeCString(c,tokens);
        return JS_ThrowRangeError(c,"invalid class length");
    }
    const Style s=Style::resolve(tokens,state,width);
    JS_FreeCString(c,tokens);
    JSValue obj=JS_NewObjectProto(c,JS_NULL);
    if(JS_IsException(obj))return obj;
    bool ok=true;
    auto number=[&](const char *name,int value){
        if(ok && value>=0)ok=JS_SetPropertyStr(c,obj,name,JS_NewInt32(c,value))>=0;
    };
    auto str=[&](const char *name,const char *value){
        if(ok)ok=JS_SetPropertyStr(c,obj,name,JS_NewString(c,value))>=0;
    };
    auto dimension=[&](const char *name,int value){
        if(value==-2)str(name,"100%");else number(name,value);
    };
    auto align=[&](const char *name,int value){
        const char *values[]={"flex-start","center","flex-end","space-between","stretch","space-around","space-evenly"};
        if(value>=0 && value<=Style::Evenly)str(name,values[value]);
    };
    auto color=[&](const char *name,uint32_t value){
        if(ok)ok=JS_SetPropertyStr(c,obj,name,JS_NewUint32(c,value))>=0;
    };
    auto offset=[&](const char *name,int value){
        if(ok && value!=-32768)ok=JS_SetPropertyStr(c,obj,name,JS_NewInt32(c,value))>=0;
    };
    number("duration",s.duration);
    if(s.animation>0)number("animation",s.animation);
    if(s.rotate)offset("rotate",s.rotate);
    if(s.scale!=100)number("boxScale",s.scale);
    if(s.skewX)offset("skewX",s.skewX);
    if(s.skewY)offset("skewY",s.skewY);
    if(s.translateX)offset("translateX",s.translateX);
    if(s.translateY)offset("translateY",s.translateY);
    if(s.shadow>=0) {
        number("shadow",s.shadow);
        offset("shadowX",s.shadowX);
        offset("shadowY",s.shadowY);
        offset("shadowSpread",s.shadowSpread);
        color("shadowColor",s.shadowColor);
        number("insetShadow",s.insetShadow?1:0);
    }
    if(s.hasBackground)color("backgroundColor",s.background);
    if(s.hasGradient()) {
        if(s.stop>0)number("stop",s.stop);
        number("gradient",s.gradient);
        color("from",s.from);
        color("to",s.to);
        if(s.hasVia)color("via",s.via);
    }
    if(s.hasColor)color("color",s.color);
    if(s.hasBorderColor)color("borderColor",s.borderColor);
    dimension("width",s.width);
    dimension("height",s.height);
    number("minWidth",s.minWidth);
    number("minHeight",s.minHeight);
    number("maxWidth",s.maxWidth);
    number("maxHeight",s.maxHeight);
    number("paddingLeft",s.paddingLeft);
    number("paddingRight",s.paddingRight);
    number("paddingTop",s.paddingTop);
    number("paddingBottom",s.paddingBottom);
    number("marginLeft",s.marginLeft);
    number("marginRight",s.marginRight);
    number("marginTop",s.marginTop);
    number("marginBottom",s.marginBottom);
    if(s.absolute>=0)str("position",s.absolute?"absolute":"relative");
    if(s.overflowHidden>=0)str("overflow",s.overflowHidden?"hidden":"visible");
    offset("left",s.left);
    offset("right",s.right);
    offset("top",s.top);
    offset("bottom",s.bottom);
    number("gridColumns",s.columns);
    number("gap",s.gap);
    number("flex",s.flex);
    if(s.row>=0)str("flexDirection",s.row?"row":"column");
    if(s.wrap>=0)str("flexWrap",s.wrap?"wrap":"nowrap");
    align("alignItems",s.align);
    align("justifyContent",s.justify);
    number("fontSize",s.fontSize);
    if(s.bold>=0)str("fontWeight",s.bold?"bold":"normal");
    if(s.textAlign>=0)str("textAlign",s.textAlign==Style::Center?"center":s.textAlign==Style::End?"right":"left");
    number("lineHeight",s.lineHeight);
    number("borderRadius",s.radius);
    number("borderWidth",s.borderWidth);
    if(s.opacity>=0 && ok)ok=JS_SetPropertyStr(c,obj,"opacity",JS_NewFloat64(c,s.opacity/100.0))>=0;
    if(ok)return obj;
    JS_FreeValue(c,obj);
    return JS_EXCEPTION;
}

JSValue stats(JSContext *c,JSValueConst,int,JSValueConst*) {
    WidgetTree *t=tree();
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
    JS_SetPropertyStr(c,obj,"batchFrames",JS_NewFloat64(c,t?t->batchFrames:0));
    JS_SetPropertyStr(c,obj,"fullFrames",JS_NewFloat64(c,t?t->fullFrames:0));
    JS_SetPropertyStr(c,obj,"partialFrames",JS_NewFloat64(c,t?t->partialFrames:0));
    JS_SetPropertyStr(c,obj,"skippedFrames",JS_NewFloat64(c,t?t->skippedFrames:0));
    JS_SetPropertyStr(c,obj,"submitted",JS_NewFloat64(c,t?t->submitted:0));
    JS_SetPropertyStr(c,obj,"retained",JS_NewFloat64(c,t?t->retained:0));
    JS_SetPropertyStr(c,obj,"dirtyPixels",JS_NewFloat64(c,t?t->dirtyPixels:0));
    JS_SetPropertyStr(c,obj,"damageCalls",JS_NewFloat64(c,t?t->damageCalls:0));
    JSValue types=JS_NewObjectProto(c,JS_NULL);
    if(JS_IsException(types)) { JS_FreeValue(c,obj); return JS_EXCEPTION; }
    for(int i=0;t && i<KindCount;++i) {
        const auto &a=t->types[i];
        JSValue totals=JS_NewObjectProto(c,JS_NULL);
        if(JS_IsException(totals)) {
            JS_FreeValue(c,obj); JS_FreeValue(c,types); return JS_EXCEPTION;
        }
        JS_SetPropertyStr(c,totals,"live",JS_NewUint32(c,a.live));
        JS_SetPropertyStr(c,totals,"painted",JS_NewUint32(c,a.painted));
        JS_SetPropertyStr(c,totals,"events",JS_NewUint32(c,a.events));
        JS_SetPropertyStr(c,types,names[i],totals);
    }
    JS_SetPropertyStr(c,obj,"types",types);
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
        {"nativeXwinSelect",selectClasses,2},
        {"nativeXwinStyle",widgetStyle,3},{"nativeXwinBatch",batch,4},{"nativeXwinBegin",begin,2},{"nativeXwinNode",node,15},{"nativeXwinValue",controlValue,1},{"nativeXwinEnd",end,0},
        {"nativeXwinScroll",scrollPosition,1},{"nativeXwinEvent",event,4},{"nativeXwinEdit",edit,1},{"nativeXwinStats",stats,0}
    };
    for(const auto &e:api)
        JS_SetPropertyStr(c,global,e.name,JS_NewCFunction(c,e.fn,e.name,e.arity));
}
