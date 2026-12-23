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
#include "wayland.h"
graph_t *nsh_shader_target(void);
int nsh_wl_unchanged(void) __attribute__((weak));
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
enum Flags { Press=1, Input=2, Wheel=4, Drag=8, Focus=16, Hover=32, Drop=64, LiveSurface=128 };
constexpr int MaxNodes=4096;

struct Value {
    JSContext *ctx;
    JSValue v;
    Value(JSContext *c, JSValue data):ctx(c),v(data) {}
    ~Value() { JS_FreeValue(ctx,v); }
    Value(const Value&) = delete;
};

// Numeric paint runs are owned by the retained record. Text uses QuickJS
// references, so changing or detaching the sender's buffer cannot affect replay.
struct Runs {
    bool packed=false;
    mutable bool noIcon=false,noCustom=false;
    enum Storage { Empty, Rect, Line, Extended } storage=Empty;
    int rects=0,lines=0;
    // The two common cases fit in the space of four pointers. Do not
    // store self-pointers: records can move during a sparse commit.
    union {
        int32_t rect[7];
        struct { int32_t coords[4]; JSValue value; } line;
        struct { int32_t *data,*lineData; JSValue *text; } ext;
    } payload{};
    const int32_t *numbers(bool text) const {
        if(storage==Line)return payload.line.coords;
        if(storage==Rect)return payload.rect;
        return storage==Extended?(text?payload.ext.lineData:payload.ext.data):nullptr;
    }
    JSValue text(int i) const {
        return storage==Line?payload.line.value:payload.ext.text[i];
    }
    void clear(JSContext *ctx) {
        if(storage==Line)JS_FreeValue(ctx,payload.line.value);
        if(storage!=Extended)return;
        auto &e=payload.ext;
        if(e.text)for(int i=0;i<lines;i++)JS_FreeValue(ctx,e.text[i]);
        delete[] e.text;
        delete[] e.data;
    }
};

struct Paint {
    JSContext *ctx;
    JSValueConst spec;
    grect_t clip;
    bool replay=false,ok=false;
    JSValueConst painter=JS_UNDEFINED;
    int slot=-1;
    bool before=false;
    const Runs *packed=nullptr;

    bool surface() {
        JSValue id=JS_NewInt32(ctx,slot);
        Value result(ctx,JS_Call(ctx,painter,JS_UNDEFINED,1,&id));
        nsh_clip(clip.x,clip.y,clip.w,clip.h);
        return !JS_IsException(result.v);
    }

    bool drawLine(const int32_t *a,JSValueConst line) {
        size_t len;
        const char *s=JS_ToCStringLen(ctx,&len,line);
        if(!s)return false;
        if(len>4096 || a[2]<1 || a[2]>128) {
            JS_FreeCString(ctx,s);
            JS_ThrowRangeError(ctx,"invalid widget text run");
            return false;
        }
        nsh_text(a[0],a[1],a[2],a[3],s);
        JS_FreeCString(ctx,s);
        return true;
    }

    bool runs(const char *key,bool lines) {
        if(packed) {
            if(lines) {
                const int32_t *a=packed->numbers(true);
                for(int i=0;i<packed->lines;i++,a+=4)
                    if(!drawLine(a,packed->text(i)))return false;
                return true;
            }
            if(!packed->rects)return true;
            if(packed->storage==Runs::Rect) {
                const int32_t *a=packed->payload.rect+1;
                nsh_rect(a[0],a[1],a[2],a[3],a[4],a[5]);
                return true;
            }
        }
        const int32_t *cursor=packed?packed->numbers(lines):nullptr;
        Value list(ctx,packed?JS_UNDEFINED:JS_GetPropertyStr(ctx,spec,key));
        if(JS_IsException(list.v)) return false;
        int64_t count;
        if(packed)count=lines?packed->lines:packed->rects;
        else if(JS_IsUndefined(list.v)) return true;
        else if(!JS_IsArray(list.v) || JS_GetLength(ctx,list.v,&count)<0 || count>8192) {
            JS_ThrowRangeError(ctx,"invalid widget drawing list");
            return false;
        }
        for(int i=0;i<count;++i) {
            Value run(ctx,packed?JS_UNDEFINED:JS_GetPropertyUint32(ctx,list.v,i));
            if(JS_IsException(run.v)) return false;
            int32_t a[29];
            const int size=lines?4:6;
            int64_t fields=size;
            if(packed) {
                if(!lines)fields=*cursor++;
                memcpy(a,cursor,fields*sizeof(int32_t));
                cursor+=fields;
            } else for(int j=0;j<size;++j) {
                Value v(ctx,JS_GetPropertyUint32(ctx,run.v,j));
                if(JS_IsException(v.v) || JS_ToInt32(ctx,&a[j],v.v)) return false;
                if(j<size-1 && (a[j]<-32768 || a[j]>32767)) {
                    JS_ThrowRangeError(ctx,"invalid widget coordinate");
                    return false;
                }
            }
            if(!lines) {
                if(!packed && JS_GetLength(ctx,run.v,&fields)<0)return false;
                if(fields==29) {
                    int32_t *fx=a;
                    if(!packed)for(int j=6;j<29;++j) {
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
                    if(packed) {
                        style.to=a[6];style.gradient=a[7];
                        if(style.hasVia)style.via=a[8];
                    } else {
                        Value to(ctx,JS_GetPropertyUint32(ctx,run.v,6));
                        if(JS_IsException(to.v) || JS_ToUint32(ctx,&style.to,to.v))return false;
                        Value direction(ctx,JS_GetPropertyUint32(ctx,run.v,7));
                        if(JS_IsException(direction.v) || JS_ToInt32(ctx,&style.gradient,direction.v))return false;
                        if(style.hasVia) {
                            Value via(ctx,JS_GetPropertyUint32(ctx,run.v,8));
                            if(JS_IsException(via.v) || JS_ToUint32(ctx,&style.via,via.v))return false;
                        }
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
            if(JS_IsException(line.v) || !drawLine(a,line.v))return false;
        }
        return true;
    }

    bool icon() {
        if(packed && packed->noIcon)return true;
        Value data(ctx,JS_GetPropertyStr(ctx,spec,"icon"));
        if(JS_IsException(data.v)) return false;
        if(JS_IsUndefined(data.v) || JS_IsNull(data.v)) {
            if(packed)packed->noIcon=true;
            return true;
        }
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
        if(slot>=0 && before && !surface())return;
        if(!runs("rects",false) || !icon()) return;
        if(slot>=0 && !before && !surface())return;
        Value fn(ctx,packed && packed->noCustom?JS_UNDEFINED:JS_GetPropertyStr(ctx,spec,"custom"));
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
        if(packed)packed->noCustom=true;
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
    static constexpr int Capacity=16;
    grect_t frame, rects[Capacity];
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
            int near=-1;
            int64_t cost=INT64_MAX;
            for(int j=0;j<count;j++) {
                grect_t both=unite(rects[j],r), intersect=r;
                if(grect_insect(&rects[j],&intersect)) { near=j; cost=-1; break; }
                int64_t extra=(int64_t)both.w*both.h-(int64_t)rects[j].w*rects[j].h-(int64_t)r.w*r.h;
                if(extra<cost) { near=j; cost=extra; }
            }
            if(count<Capacity && cost>0) { rects[count++]=r; return; }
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
struct CommandRow {
    int32_t v[12]={};
    int mask=0;
    Kind kind=View;
    JSValue label=JS_UNDEFINED,spec=JS_UNDEFINED,meta=JS_UNDEFINED;
    Runs runs;
    void release(JSContext *ctx) {
        JS_FreeValue(ctx,label);
        JS_FreeValue(ctx,spec);
        JS_FreeValue(ctx,meta);
        runs.clear(ctx);
    }
};

// The batch Guard excludes recursive submissions across all windows. The
// shared high-water storage never owns a JS reference outside a batch.
struct CommandScratch {
    int32_t *snapshot=nullptr;
    CommandRow *rows=nullptr;
    int words=0,slots=0;
    unsigned grows=0;

    template<class T>
    bool reserve(T *&data,int &capacity,int needed) {
        if(needed<=capacity)return true;
        int n=32;
        while(n<needed)n*=2;
        // Nothing in the previous batch needs copying. Free before growing
        // so a large frame does not temporarily require two full snapshots.
        delete[] data;
        capacity=0;
        data=new (std::nothrow) T[n];
        if(!data)return false;
        capacity=n;
        ++grows;
        return true;
    }
    void reset() {
        delete[] snapshot;
        delete[] rows;
        *this={};
    }
} scratch;

struct Cache {
    // Keep the underlay memory budget fixed even on heavily fragmented frames.
    Underlay layers[8];
    void invalidateLayers() { for(auto &layer:layers)layer.clear(); }
    struct Record {
        bool moving=false, pending=false, emptyView=false;
        void damageInk(Region &damage) const {
            if(!emptyView) damage.add(clip);
        }
        uint64_t updated=0;
        JSValue row=JS_UNDEFINED;
        CommandRow *command=nullptr;
        void clear(JSContext *ctx) {
            JS_FreeValue(ctx,row);
            row=JS_UNDEFINED;
            if(command)command->release(ctx);
            command=nullptr;
        }
        void install(JSContext *ctx,CommandRow *next,CommandRow *slot) {
            if(command && !(next->mask&(1<<13))) {
                next->runs=command->runs;
                command->runs={};
            }
            clear(ctx);
            command=slot;
            *command=*next;
            // Transfer owned references and packed runs exactly once.
            *next={};
        }
        int parent=-1;
        grect_t clip={};
    };
    JSContext *ctx;
    Record records[MaxNodes];
    // Persistent slots are addressed by widget ID, independently of tree
    // topology. Shrinking clears ownership but keeps blocks for re-expansion.
    static constexpr int BlockSize=32;
    CommandRow *blocks[MaxNodes/BlockSize]={};
    unsigned blockCount=0;
    bool reserveSlots(int n) {
        while(blockCount*BlockSize<(unsigned)n) {
            auto *block=new (std::nothrow) CommandRow[BlockSize];
            if(!block)return false;
            blocks[blockCount++]=block;
        }
        return true;
    }
    CommandRow *slot(int i) { return blocks[i/BlockSize]+i%BlockSize; }
    int count=0,workspace=-1,w=0,h=0;
    bool valid=false;
    explicit Cache(JSContext *c):ctx(c) {}
    void truncate(int n) {
        while(count>n) {
            Record &r=records[--count];
            r.clear(ctx);
            r=Record{};
        }
    }
    ~Cache() {
        truncate(0);
        while(blockCount)delete[] blocks[--blockCount];
    }
};

struct Branch;
struct WidgetTree {
    Cache *cache=nullptr;
    uint64_t commandFrames=0,commandRows=0,commandFields=0,commandBytes=0,commandRefs=0,commandRuns=0;
    uint64_t batchFrames=0,fullFrames=0,partialFrames=0,skippedFrames=0;
    uint64_t sparseRows=0,sparseFrames=0,patchFrames=0,submitted=0,retained=0,dirtyPixels=0,damageCalls=0;
    uint64_t damageRects=0,envelopePixels=0;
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

bool render(JSContext *c,Branch *b,JSValueConst spec,grect_t clip,
            JSValueConst painter=JS_UNDEFINED,int slot=-1,const Runs *packed=nullptr) {
    if(!JS_IsObject(spec) || b->bounds.w<=0 || b->bounds.h<=0 ||
       clip.w<=0 || clip.h<=0) return true;
    if(!(b->flags&LiveSurface))slot=-1;
    if(slot>=0 && !JS_IsFunction(c,painter)) {
        JS_ThrowTypeError(c,"missing live surface painter");
        return false;
    }
    Paint paint={c,spec,clip,b->owner->cache!=nullptr,false,painter,slot,b->kind==Shader,packed};
    b->paint=&paint;
    b->control->update();
    b->surface->render(nsh_shader_target(),&b->owner->theme);
    b->paint=nullptr;
    if(!paint.ok) return false;
    b->owner->painted++;
    b->owner->types[b->kind].painted++;
    return true;
}

JSValue bindNode(JSContext *c,int argc,JSValueConst *a,bool immediate,int patch=-1,const CommandRow *cmd=nullptr) {
    WidgetTree *t=tree();
    int32_t input[12];
    const int32_t *v=cmd?cmd->v:input;
    if(!cmd)for(int i=0;i<12;++i) if(i!=2) {
        if(JS_ToInt32(c,&input[i],a[i])) return JS_EXCEPTION;
        if(v[i]<-1048576 || v[i]>1048576) return JS_ThrowRangeError(c,"widget bounds");
    }
    int id=v[0],parent=v[1];
    if(id!=(patch<0?t->count:patch) || id>=MaxNodes || parent < -1 || parent>=id)
        return JS_ThrowRangeError(c,"widget hierarchy");
    Branch *p=parent<0?t->top:t->nodes[parent];
    if(p->depth>=128) return JS_ThrowRangeError(c,"widget nesting");
    Kind k=View;
    if(cmd)k=cmd->kind;
    else {
        const char *type=JS_ToCString(c,a[2]);
        if(!type)return JS_EXCEPTION;
        for(int i=0;i<KindCount;i++)if(!strcmp(names[i],type))k=static_cast<Kind>(i);
        JS_FreeCString(c,type);
    }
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
    Branch *b=patch<0?p->child():t->nodes[id];
    if(patch<0) {
        t->nodes[id]=b;
        t->count++;
    } else if(b->kind!=k || b->getFather()!=p || ((b->flags^v[11])&Focus) ||
              k==Outline || k==Entry || k==PopupPanel || k==Command) {
        return JS_ThrowTypeError(c,"invalid sparse hierarchy");
    }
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
    if(patch<0) ++t->types[k].live;
    // Children use relative coordinates but submitted bounds are absolute.
    // An unchanged child of a moving container needs a new local offset.
    if(patch>=0 && (b->bounds.x!=v[3] || b->bounds.y!=v[4])) {
        for(auto *q=b->cursor;q && q->control;q=static_cast<Branch*>(q->getNext()))
            q->setArea(q->bounds.x-v[3],q->bounds.y-v[4],q->bounds.w,q->bounds.h);
    }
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
    // A stable controlled EditLine must restore rejected native edits.
    // Read-only captions need no conversion or allocation on paint-only changes.
    bool keepLabel=patch>=0 && cmd && !(cmd->mask&0x1000);
    if(k==Edit || (!keepLabel && (k==Caption || k==Push || k==Command || k==Paragraph || k==Entry))) {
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

static int emptyViewPaint(JSContext *c,JSValueConst spec,const Runs *packed) {
    if(packed && (packed->lines || packed->rects))return 0;
    const char *runs[]={"rects","lines"};
    if(!packed)for(auto name:runs) {
        Value data(c,JS_GetPropertyStr(c,spec,name));
        if(JS_IsException(data.v))return -1;
        if(!JS_IsArray(data.v))return 0;
        int64_t n;
        if(JS_GetLength(c,data.v,&n)<0)return -1;
        if(n)return 0;
    }
    Value icon(c,JS_GetPropertyStr(c,spec,"icon"));
    if(JS_IsException(icon.v))return -1;
    if(!JS_IsUndefined(icon.v))return 0;
    Value custom(c,JS_GetPropertyStr(c,spec,"custom"));
    return JS_IsException(custom.v)?-1:JS_IsUndefined(custom.v);
}

bool bindRecord(JSContext *c,Cache::Record &record,int id,bool patch=false) {
    int64_t n;
    CommandRow *cmd=record.command;
    JSValue args[15];
    int i=0;
    if(cmd) {
        n=15;
        args[12]=cmd->label;
        args[13]=cmd->spec;
        args[14]=cmd->meta;
    } else {
        if(!JS_IsArray(record.row) || JS_GetLength(c,record.row,&n)<0 || (n!=14 && n!=15)) {
            JS_ThrowTypeError(c,"invalid widget record");
            return false;
        }
        for(;i<n;i++) {
            args[i]=JS_GetPropertyUint32(c,record.row,i);
            if(JS_IsException(args[i])) break;
        }
    }
    bool ok=(cmd || i==n) && !JS_IsException(bindNode(c,n,args,false,patch?id:-1,cmd));
    if(ok) {
        Branch *b=tree()->nodes[id];
        record.parent=b->getFather()==tree()->top ? -1 :
            (int)static_cast<Branch*>(b->getFather())->control->getID();
        record.clip=b->clip;
        // A layout-only View has no ink of its own. Its descendants
        // still have independent clipped rows in paint order. Keep the
        // actual clip for hit testing, rendering and structural rebinding.
        // Classify each immutable row separately so removing visible
        // content still invalidates its old pixels. Only probe large Views.
        record.emptyView=false;
        // A live painter contributes pixels without any stored paint runs.
        if(b->kind==View && !(b->flags&LiveSurface) &&
           (int64_t)b->clip.w*b->clip.h>4096 && JS_IsObject(args[13])) {
            int state=emptyViewPaint(c,args[13],cmd && cmd->runs.packed?&cmd->runs:nullptr);
            if(state<0)ok=false;
            else record.emptyView=state!=0;
        }
    }
    while(i>0) JS_FreeValue(c,args[--i]);
    return ok;
}

// Only a batch's own properties may activate the optional ABI. Inherited
// keys on Array.prototype must never redirect a legacy submission.
JSValue commandProperty(JSContext *c,JSValueConst items,const char *key) {
    JSAtom atom=JS_NewAtom(c,key);
    if(atom==JS_ATOM_NULL)return JS_EXCEPTION;
    JSPropertyDescriptor desc;
    int found=JS_GetOwnProperty(c,&desc,items,atom);
    JS_FreeAtom(c,atom);
    if(found<0)return JS_EXCEPTION;
    if(!found)return JS_UNDEFINED;
    JS_FreeValue(c,desc.getter);
    JS_FreeValue(c,desc.setter);
    if(desc.flags&JS_PROP_GETSET) {
        JS_FreeValue(c,desc.value);
        return JS_ThrowTypeError(c,"invalid widget command property");
    }
    return desc.value;
}

// NSH v1. Keep pending commands separate from the cache until the whole batch
// has passed bounds, reference count, duplicate-ID and hierarchy checks.
struct Commands {
    JSContext *ctx;
    CommandRow *rows=nullptr;
    int count=0,consumed=0,fields=0,words=0,refs=0,runs=0;
    explicit Commands(JSContext *c):ctx(c) {}
    ~Commands() {
        // Installs consume a contiguous prefix, in wire order even for
        // sparse batches. On any exception release the uncommitted suffix.
        for(int i=consumed;i<count;i++) {
            rows[i].release(ctx);
            rows[i]={};
        }
    }
    CommandRow *take() { return rows+consumed++; }
    JSValue decode(JSValueConst buffer,JSValueConst items,int n,int total,bool full,bool patch) {
        auto bad=[&]() { return JS_ThrowRangeError(ctx,"invalid widget commands"); };
        Value table(ctx,commandProperty(ctx,items,"refs"));
        if(JS_IsException(table.v))return JS_EXCEPTION;
        int64_t length;
        if(!JS_IsArrayBuffer(buffer) || !JS_IsArray(table.v) ||
           JS_GetLength(ctx,table.v,&length)<0 || length<0 || length>65536)return bad();
        size_t size;
        uint8_t *src=JS_GetArrayBuffer(ctx,&size,buffer);
        if(!src)return JS_EXCEPTION;
        if(size<16 || size%4)return bad();
        int32_t header[4];
        memcpy(header,src,sizeof(header));
        words=header[1];
        if(header[0]!=0x4e534801 || words<4+2*n || words>262144 ||
           words>int(size/4) || header[2]!=n || header[3]!=length)return bad();
        // A reference getter may detach, resize or overwrite the source.
        if(!scratch.reserve(scratch.snapshot,scratch.words,words) ||
           !scratch.reserve(scratch.rows,scratch.slots,n))return JS_ThrowOutOfMemory(ctx);
        auto *snapshot=scratch.snapshot;
        rows=scratch.rows;
        memcpy(snapshot,src,words*sizeof(int32_t));
        int pos=4;
        uint32_t seen[MaxNodes/32]={};
        Cache *cache=full?nullptr:tree()->cache;
        auto ref=[&]() {
            if(refs>=length)return bad();
            return JS_GetPropertyUint32(ctx,table.v,refs++);
        };
        for(int i=0;i<n;i++) {
            if(words-pos<2)return bad();
            int id=snapshot[pos++],mask=snapshot[pos++];
            if(id<0 || id>=total || (full && id!=i) || (mask&~0xfffe) ||
               ((mask&0x8000) && !(mask&0x2000)))return bad();
            uint32_t bit=1u<<(id%32);
            if(seen[id/32]&bit)return bad();
            seen[id/32]|=bit;
            auto *old=cache && id<cache->count?cache->records[id].command:nullptr;
            if(!old && (mask&0x7ffe)!=0x7ffe)return full?bad():JS_FALSE;
            if(patch && !old)return JS_FALSE;
            auto *r=&rows[count++];
            if(old)memcpy(r->v,old->v,sizeof(r->v));
            r->v[0]=id;
            r->mask=mask;
            for(int j=1;j<12;j++)if(j!=2 && (mask&(1<<j))) {
                if(pos>=words)return bad();
                int v=snapshot[pos++];
                if(v < -1048576 || v>1048576)return bad();
                r->v[j]=v;
                ++fields;
            }
            if(r->v[1]<-1 || r->v[1]>=id)return bad();
            if(mask&4) {
                Value type(ctx,ref());
                if(JS_IsException(type.v))return JS_EXCEPTION;
                if(!JS_IsString(type.v))return bad();
                const char *s=JS_ToCString(ctx,type.v);
                if(!s)return JS_EXCEPTION;
                for(int k=0;k<KindCount;k++)if(!strcmp(names[k],s))r->kind=static_cast<Kind>(k);
                JS_FreeCString(ctx,s);
                ++fields;
            } else r->kind=old->kind;
            if(patch) {
                Branch *b=tree()->nodes[id];
                if(r->v[1]!=cache->records[id].parent || r->kind!=b->kind ||
                   ((r->v[11]^b->flags)&Focus) || b->kind==Outline || b->kind==Entry ||
                   b->kind==PopupPanel || b->kind==Command)return bad();
            }
            r->label=(mask&0x1000)?ref():JS_DupValue(ctx,old->label);
            if(JS_IsException(r->label))return JS_EXCEPTION;
            r->spec=(mask&0x2000)?ref():JS_DupValue(ctx,old->spec);
            if(JS_IsException(r->spec))return JS_EXCEPTION;
            r->meta=(mask&0x4000)?ref():JS_DupValue(ctx,old->meta);
            if(JS_IsException(r->meta))return JS_EXCEPTION;
            fields+=!!(mask&0x1000)+!!(mask&0x2000)+!!(mask&0x4000);
            if(!JS_IsObject(r->spec) && !JS_IsNull(r->spec))return bad();
            if(!JS_IsObject(r->meta) && !JS_IsNull(r->meta) && !JS_IsUndefined(r->meta))return bad();
            if(!(mask&0x8000))continue;
            if(words-pos<2 || !JS_IsObject(r->spec))return bad();
            Runs &p=r->runs;
            p.packed=true;
            p.rects=snapshot[pos++];
            p.lines=snapshot[pos++];
            if(p.rects<0 || p.lines<0 || p.rects>8192 || p.lines>8192)return bad();
            runs+=p.rects+p.lines;
            const int start=pos;
            for(int j=0;j<p.rects;j++) {
                if(pos>=words)return bad();
                int len=snapshot[pos++];
                if((len!=6 && len!=8 && len!=9 && len!=29) || words-pos<len)return bad();
                const int32_t *v=snapshot+pos;
                if((len==8 || len==9) && (v[7]<0 || v[7]>7))return bad();
                for(int k=0;k<len;k++) {
                    if(k==5 || (len!=29 && k>=6) || k==7 || k==9 || k==10 || k==11 ||
                       k==18 || k==21)continue;
                    if(v[k]<-32768 || v[k]>32767)return bad();
                }
                pos+=len;
            }
            int linesAt=pos-start;
            if(words-pos<4*p.lines || length-refs<p.lines)return bad();
            for(int j=0;j<p.lines;j++,pos+=4) {
                const int32_t *v=snapshot+pos;
                if(v[0]<-32768 || v[0]>32767 || v[1]<-32768 || v[1]>32767 ||
                   v[2]<1 || v[2]>128)return bad();
            }
            if(pos==start)continue;
            if(pos-start==7) {
                p.storage=Runs::Rect;
                memcpy(p.payload.rect,snapshot+start,sizeof(p.payload.rect));
                continue;
            }
            if(pos-start==4) {
                p.storage=Runs::Line;
                p.payload.line={};
                auto &line=p.payload.line;
                memcpy(line.coords,snapshot+start,sizeof(line.coords));
                line.value=ref();
                if(JS_IsException(line.value))return JS_EXCEPTION;
                if(!JS_IsString(line.value))return bad();
                continue;
            }
            p.storage=Runs::Extended;
            p.payload.ext={};
            auto &e=p.payload.ext;
            e.data=new (std::nothrow) int32_t[pos-start];
            if(!e.data)return JS_ThrowOutOfMemory(ctx);
            memcpy(e.data,snapshot+start,(pos-start)*sizeof(int32_t));
            e.lineData=e.data+linesAt;
            if(p.lines) {
                e.text=new (std::nothrow) JSValue[p.lines];
                if(!e.text)return JS_ThrowOutOfMemory(ctx);
                for(int j=0;j<p.lines;j++)e.text[j]=JS_UNDEFINED;
                for(int j=0;j<p.lines;j++) {
                    e.text[j]=ref();
                    if(JS_IsException(e.text[j]))return JS_EXCEPTION;
                    if(!JS_IsString(e.text[j]))return bad();
                }
            }
        }
        if(pos!=words || refs!=length)return bad();
        if(cache)for(int i=cache->count;i<total;i++)if(!(seen[i/32]&(1u<<(i%32))))return JS_FALSE;
        return JS_TRUE;
    }
};

// Retained records contain only replayable drawing data. The optional
// trailing live painter is borrowed synchronously for this frame alone.
// Its rows are always resubmitted, so damage covers each entire clip.
// Region::add merges intersecting damage before composition. This also
// prevents a video frame or a shader from running twice in one batch.
JSValue batch(JSContext *c,JSValueConst,int argc,JSValueConst *args) {
    graph_t *g=nsh_shader_target();
    // Sparse ABI: changed rows, damage, final count, stable topology.
    // Four/five arguments retain the dense and paint-clock contracts.
    auto index=[c](JSValueConst v,int32_t &i) {
        double d;
        if(!JS_IsNumber(v) || JS_ToFloat64(c,&d,v) || !(d>=0 && d<=MaxNodes))return false;
        i=(int32_t)d;
        return i==d;
    };
    JSValueConst painter=JS_UNDEFINED;
    if((argc==5 || argc==7) && JS_IsFunction(c,args[argc-1]))painter=args[--argc];
    bool clockPatch=argc==7;
    if(clockPatch && (!JS_IsBool(args[6]) || !JS_ToBool(c,args[6])))
        return JS_ThrowTypeError(c,"invalid motion batch");
    bool sparse=argc==6 || clockPatch;
    if(busy || !g || (!sparse && argc!=4 && argc!=5) || !JS_IsArray(args[2]))
        return JS_ThrowTypeError(c,"invalid widget batch");
    Guard guard;
    int64_t count;
    if(JS_GetLength(c,args[2],&count)<0 || count<0 || count>MaxNodes)
        return JS_ThrowRangeError(c,"too many widgets");
    bool full=JS_IsNull(args[3]);
    if(!full && (!tree() || !tree()->cache || !tree()->cache->valid)) return JS_FALSE;
    int changed=0;
    bool patch=false;
    if(sparse) {
        int32_t n,w,h;
        if(full || !JS_IsBool(args[5]) || !index(args[4],n) ||
           n<count || n>MaxNodes || JS_ToInt32(c,&w,args[0]) || JS_ToInt32(c,&h,args[1]))
            return JS_ThrowTypeError(c,"invalid sparse batch");
        if(w!=g->w || h!=g->h || w!=tree()->cache->w || h!=tree()->cache->h)return JS_FALSE;
        patch=JS_ToBool(c,args[5]) && n==tree()->count && n==tree()->cache->count;
        if(clockPatch && !patch)return JS_FALSE;
        changed=count;
        count=n;
    }
    Commands commands(c);
    Value buffer(c,commandProperty(c,args[2],"cmd"));
    if(JS_IsException(buffer.v))return JS_EXCEPTION;
    const bool binary=!JS_IsUndefined(buffer.v);
    if(binary) {
        if(!full && !sparse)return JS_ThrowTypeError(c,"invalid command batch");
        JSValue result=commands.decode(buffer.v,args[2],full?count:changed,count,full,patch);
        if(JS_IsException(result) || !JS_ToBool(c,result))return result;
    }
    if(!patch && JS_IsException(startFrame(c,args))) return JS_EXCEPTION;
    WidgetTree *t=tree();
    if(!t->cache) t->cache=new (std::nothrow) Cache(c);
    if(!t->cache) return JS_ThrowOutOfMemory(c);
    Cache &cache=*t->cache;
    cache.valid=false;
    if(binary && !cache.reserveSlots(count))return JS_ThrowOutOfMemory(c);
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
    bool motion=(clockPatch || (argc==5 && JS_IsBool(args[4]) && JS_ToBool(c,args[4]))) &&
                !reset && count==cache.count;
    bool invalidate=!motion;
    if(sparse) {
        // Store changed rows by absolute slot. Structural edits still walk
        // native branches in order, without importing retained slots from JS.
        t->building=true;
        for(int j=0;j<changed;j++) {
            int32_t id;
            Value row(c,binary?JS_UNDEFINED:JS_GetPropertyUint32(c,args[2],j));
            if(binary)id=commands.rows[j].v[0];
            else {
                if(JS_IsException(row.v))return JS_EXCEPTION;
                if(!JS_IsArray(row.v))return JS_ThrowTypeError(c,"invalid sparse row");
                Value key(c,JS_GetPropertyUint32(c,row.v,0));
                if(JS_IsException(key.v))return JS_EXCEPTION;
                if(!index(key.v,id) || id>=count)
                    return JS_ThrowRangeError(c,"invalid sparse slot");
            }
            Cache::Record &r=cache.records[id];
            if(r.updated==t->batchFrames+1)return JS_ThrowTypeError(c,"duplicate sparse slot");
            if(!reset)r.damageInk(damage);
            if(id>=cache.count)cache.count=id+1;
            if(binary)r.install(c,commands.take(),cache.slot(id));
            else {
                r.clear(c);
                r.row=JS_DupValue(c,row.v);
            }
            r.updated=t->batchFrames+1;
            r.pending=!patch;
            if(patch) {
                if(!bindRecord(c,r,id,true))return JS_EXCEPTION;
                if(!reset)r.damageInk(damage);
            }
        }
        if(patch) {
            if(motion) {
                // Cached underlays remain valid only while the same slots
                // are moving. No retained row crosses the JS boundary.
                for(int i=0;i<count;i++) {
                    Cache::Record &r=cache.records[i];
                    bool moving=r.updated==t->batchFrames+1;
                    if(r.moving!=moving)invalidate=true;
                    r.moving=moving;
                }
            }
            t->reused+=count-changed;
        }
    }
    if(!patch)for(int i=0;i<count;i++) {
        Cache::Record &record=cache.records[i];
        if(sparse) {
            if(i>=cache.count || (!record.command && JS_IsUndefined(record.row)))return JS_FALSE;
            if((record.pending || !reuseNode(t,record,i)) && !bindRecord(c,record,i))return JS_EXCEPTION;
            if(record.pending && !reset)record.damageInk(damage);
            record.pending=false;
            record.moving=false;
            continue;
        }
        if(binary) {
            if(i>=cache.count)cache.count++;
            record.install(c,commands.take(),cache.slot(i));
            record.pending=record.moving=false;
            if(!bindRecord(c,record,i))return JS_EXCEPTION;
            changed++;
            continue;
        }
        Value input(c,JS_GetPropertyUint32(c,args[2],i));
        if(JS_IsException(input.v)) return JS_EXCEPTION;
        record.pending=false;
        bool moving=motion && !JS_IsNull(input.v);
        if(moving!=record.moving)invalidate=true;
        record.moving=moving;
        if(JS_IsNull(input.v)) {
            if(full || i>=cache.count) return JS_FALSE;
            if(!reuseNode(t,record,i) && !bindRecord(c,record,i)) return JS_EXCEPTION;
        } else {
            if(i<cache.count) {
                if(!reset) record.damageInk(damage);
                record.clear(c);
            } else cache.count++;
            record.row=JS_DupValue(c,input.v);
            if(!bindRecord(c,record,i)) return JS_EXCEPTION;
            if(!reset) record.damageInk(damage);
            changed++;
        }
    }
    if(!reset) for(int i=count;i<cache.count;i++) cache.records[i].damageInk(damage);
    cache.truncate(count);
    if(invalidate)cache.invalidateLayers();
    // Invalidate old pixels first, then composite every intersecting layer
    // back to front (including unchanged siblings and transparent overlays).
    uint64_t pixels=0;
    for(int d=0;d<damage.count;d++) {
        grect_t r=damage.rects[d];
        pixels+=(uint64_t)r.w*r.h;
        graph_unset_clip(g);
        Underlay *layer=d<8?&cache.layers[d]:nullptr;
        int cut=-1;
        if(motion && layer) {
            for(int i=0;i<count;i++) {
                if(!cache.records[i].moving)continue;
                grect_t clip=cache.records[i].clip;
                if(clip.w>0 && clip.h>0 && grect_insect(&r,&clip)) { cut=i; break; }
            }
        }
        bool restored=motion && layer && layer->restore(g,r,cut);
        if(!restored)graph_set(g,r.x,r.y,r.w,r.h,0);
        const bool partial=(r.w!=g->w || r.h!=g->h);
        for(int i=restored?cut:0;i<count;i++) {
            if(i==cut && !restored && layer)layer->save(g,r,cut);
            // Layout-only containers never draw. Their children still
            // have their own records. Keep full-frame accounting intact.
            if(partial && cache.records[i].emptyView)continue;
            grect_t clip=cache.records[i].clip;
            if(clip.w<=0 || clip.h<=0 || !grect_insect(&r,&clip)) continue;
            const CommandRow *cmd=cache.records[i].command;
            Value spec(c,cmd?JS_DupValue(c,cmd->spec):JS_GetPropertyUint32(c,cache.records[i].row,13));
            if(JS_IsException(spec.v) || !render(c,t->nodes[i],spec.v,clip,painter,i,cmd && cmd->runs.packed?&cmd->runs:nullptr)) return JS_EXCEPTION;
        }
    }
    if(patch)t->building=false;
    else finishFrame(t);
    cache.workspace=ws;
    cache.w=g->w;
    cache.h=g->h;
    cache.valid=true;
    if(sparse) {
        ++t->sparseFrames;
        t->sparseRows+=changed;
        if(patch)++t->patchFrames;
    }
    if(binary) {
        ++t->commandFrames;
        t->commandRows+=commands.count;
        t->commandFields+=commands.fields;
        t->commandBytes+=commands.words*4;
        t->commandRefs+=commands.refs;
        t->commandRuns+=commands.runs;
    }
    ++t->batchFrames;
    t->submitted+=changed;
    t->retained+=count-changed;
    t->dirtyPixels+=pixels;
    if(pixels==(uint64_t)g->w*g->h) {
        ++t->fullFrames;
        ++t->damageRects;
        t->envelopePixels+=pixels;
        nsh_damage(nullptr);
    } else if(!pixels) {
        ++t->skippedFrames;
        // libx still presents when on_repaint returns. An empty rectangle
        // means full damage, so stage its minimum conservative update.
        grect_t minimal={0,0,1,1};
        if(!nsh_wl_unchanged || !nsh_wl_unchanged()) nsh_damage(&minimal);
    } else {
        ++t->partialFrames;
        // libx accumulates these until the callback returns. Never send
        // the union as well: distant clips would collapse to one big copy.
        grect_t bounds=damage.rects[0];
        for(int i=0;i<damage.count;i++) {
            nsh_damage(&damage.rects[i]);
            if(i)bounds=Region::unite(bounds,damage.rects[i]);
        }
        t->damageRects+=damage.count;
        t->envelopePixels+=(uint64_t)bounds.w*bounds.h;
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
    if(!strcmp(op,"cancel")) {
        JS_FreeCString(c,op);
        t->root.drag(nullptr);
        return JS_NewInt32(c,-1);
    }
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
    JS_SetPropertyStr(c,obj,"commandScratchGrows",JS_NewUint32(c,scratch.grows));
    JS_SetPropertyStr(c,obj,"commandSlotGrows",JS_NewUint32(c,t && t->cache?t->cache->blockCount:0));
    JS_SetPropertyStr(c,obj,"commandScratchBytes",JS_NewUint32(c,
        scratch.words*sizeof(int32_t)+scratch.slots*sizeof(CommandRow)));
    JS_SetPropertyStr(c,obj,"commandFrames",JS_NewFloat64(c,t?t->commandFrames:0));
    JS_SetPropertyStr(c,obj,"commandRows",JS_NewFloat64(c,t?t->commandRows:0));
    JS_SetPropertyStr(c,obj,"commandFields",JS_NewFloat64(c,t?t->commandFields:0));
    JS_SetPropertyStr(c,obj,"commandBytes",JS_NewFloat64(c,t?t->commandBytes:0));
    JS_SetPropertyStr(c,obj,"commandRefs",JS_NewFloat64(c,t?t->commandRefs:0));
    JS_SetPropertyStr(c,obj,"commandRuns",JS_NewFloat64(c,t?t->commandRuns:0));
    JS_SetPropertyStr(c,obj,"batchFrames",JS_NewFloat64(c,t?t->batchFrames:0));
    JS_SetPropertyStr(c,obj,"fullFrames",JS_NewFloat64(c,t?t->fullFrames:0));
    JS_SetPropertyStr(c,obj,"partialFrames",JS_NewFloat64(c,t?t->partialFrames:0));
    JS_SetPropertyStr(c,obj,"skippedFrames",JS_NewFloat64(c,t?t->skippedFrames:0));
    JS_SetPropertyStr(c,obj,"sparseFrames",JS_NewFloat64(c,t?t->sparseFrames:0));
    JS_SetPropertyStr(c,obj,"sparseRows",JS_NewFloat64(c,t?t->sparseRows:0));
    JS_SetPropertyStr(c,obj,"patchFrames",JS_NewFloat64(c,t?t->patchFrames:0));
    JS_SetPropertyStr(c,obj,"submitted",JS_NewFloat64(c,t?t->submitted:0));
    JS_SetPropertyStr(c,obj,"retained",JS_NewFloat64(c,t?t->retained:0));
    JS_SetPropertyStr(c,obj,"dirtyPixels",JS_NewFloat64(c,t?t->dirtyPixels:0));
    JS_SetPropertyStr(c,obj,"damageRects",JS_NewFloat64(c,t?t->damageRects:0));
    JS_SetPropertyStr(c,obj,"envelopePixels",JS_NewFloat64(c,t?t->envelopePixels:0));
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
        if(action==1) {
            for(auto &w:windows) { delete w; w=nullptr; }
            scratch.reset();
        }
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
    JS_SetPropertyStr(c,global,"nativeXwinDirect",JS_NewInt32(c,1));
    JS_SetPropertyStr(c,global,"nativeXwinCommands",JS_NewInt32(c,1));
    JS_SetPropertyStr(c,global,"nativeXwinMotion",JS_NewInt32(c,1));
    JS_SetPropertyStr(c,global,"nativeXwinSurfaces",JS_NewInt32(c,1));
    JS_SetPropertyStr(c,global,"nativeXwinSparse",JS_NewInt32(c,1));
    for(const auto &e:api)
        JS_SetPropertyStr(c,global,e.name,JS_NewCFunction(c,e.fn,e.name,e.arity));
}

// Borrow the focused native editor's value only for synchronous clipboard copy.
extern "C" const char *nsh_focused_edit(void) {
    WidgetTree *t=tree();
    if(!t || busy || t->building) return nullptr;
    for(int i=0;i<t->count;i++) {
        Branch *b=t->nodes[i];
        if(b && b->kind==Edit && (b->flags&Focus) && b->control)
            return static_cast<EditLine*>(b->control)->getContent().c_str();
    }
    return nullptr;
}
