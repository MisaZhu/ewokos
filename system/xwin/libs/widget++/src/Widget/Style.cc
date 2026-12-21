#include <Widget/Style.h>
#include <string.h>

namespace Ewok {

StyleTheme StyleTheme::defaults(bool dark) {
    return dark ? StyleTheme{0xff1c1c1e,0xfff5f5f7,0xffaeaeb2,0xff0a84ff,0xffffffff,0xff38383a}
                : StyleTheme{0xffffffff,0xff1d1d1f,0xff636366,0xff007aff,0xffffffff,0xffd1d1d6};
}

namespace {
// Stable opcode order shared with the host compiler.
enum Field {
    W,H,MinW,MinH,MaxW,MaxH,PL,PR,PT,PB,ML,MR,MT,MB,Gap,Flex,Row,Wrap,Align,Justify,
    Size,Bold,Text,Leading,Radius,Border,Opacity,Shadow,Duration,Absolute,Overflow,Top,Bottom,Left,Right,Bg,Fg,Stroke,Gradient,From,Via,To,Transition,Columns,Fields
};
int Style::* const members[] = {
    &Style::width,&Style::height,&Style::minWidth,&Style::minHeight,&Style::maxWidth,&Style::maxHeight,
    &Style::paddingLeft,&Style::paddingRight,&Style::paddingTop,&Style::paddingBottom,
    &Style::marginLeft,&Style::marginRight,&Style::marginTop,&Style::marginBottom,
    &Style::gap,&Style::flex,&Style::row,&Style::wrap,&Style::align,&Style::justify,
    &Style::fontSize,&Style::bold,&Style::textAlign,&Style::lineHeight,
    &Style::radius,&Style::borderWidth,&Style::opacity,&Style::shadow,&Style::duration,
    &Style::absolute,&Style::overflowHidden,&Style::top,&Style::bottom,&Style::left,&Style::right
};
static_assert(sizeof members/sizeof members[0]==Bg,"Style field mismatch");
unsigned bucket(int w) {
    return w>=1536?5:w>=1280?4:w>=1024?3:w>=768?2:w>=640?1:0;
}

struct Builder {
    Style result;
    unsigned state, screen;
    StyleTheme theme;
    unsigned ranks[Fields];
    Builder(unsigned s,unsigned b,StyleTheme t):result{},state(s),screen(b),theme(t),ranks{} {
        for(auto m:members) result.*m=-1;
        result.columns=result.gradient=-1;
        result.top=result.bottom=result.left=result.right=-32768;
    }
    void operator()(StyleOp op) {
        if(op.field>=Fields || op.breakpoint>screen || (state&op.states)!=op.states) return;
        // More conditions win, then state priority, larger screen, then source order.
        unsigned rank=op.breakpoint+8*op.states;
        for(unsigned bits=op.states;bits;bits&=bits-1) rank+=256;
        if(rank<ranks[op.field]) return;
        ranks[op.field]=rank;
        if(op.field<Bg) { result.*members[op.field]=(int)op.value; return; }
        if(op.field==Columns) {result.columns=(int)op.value; return;}
        if(op.field==Gradient) {result.gradient=(int)op.value; return;}
        if(op.field==Transition) {
            if(result.duration<0) result.duration=(int)op.value;
            return;
        }
        uint32_t v=op.value;
        if(op.semantic) {
            const uint32_t colors[]={0,theme.surface,theme.primary,theme.secondary,
                                     theme.accent,theme.onAccent,theme.line};
            if(op.semantic>6) return;
            v=colors[op.semantic];
            v=(v&0xffffff)|((((v>>24)*(op.value>>24)+127)/255)<<24);
        }
        if(op.field==From) {result.from=v; result.hasFrom=true;}
        if(op.field==Via) {result.via=v; result.hasVia=true;}
        if(op.field==To) {result.to=v; result.hasTo=true;}
        if(op.field==Bg) {result.background=v; result.hasBackground=true;}
        if(op.field==Fg) {result.color=v; result.hasColor=true;}
        if(op.field==Stroke) {result.borderColor=v; result.hasBorderColor=true;}
    }
};

bool eq(const char* a,const char* b) {return strcmp(a,b)==0;}
bool prefix(const char* s,const char* p) {return strncmp(s,p,strlen(p))==0;}
int digits(const char*& p) {
    if(*p<'0'||*p>'9') return -1;
    int v=0;
    do {
        v=v*10+(*p++-'0');
        if(v>32767) return -1;
    } while(*p>='0'&&*p<='9');
    return v;
}
int number(const char* s,int scale=1) {
    if(eq(s,"px")) return 1;
    bool literal=*s=='[';
    if(literal) { ++s; scale=1; }
    int v=digits(s);
    if(v<0) return -1;
    v*=scale;
    if(scale==4 && prefix(s,".5")) { v+=2; s+=2; }
    if(literal && prefix(s,"px")) s+=2;
    return v<=32767 && (literal?eq(s,"]"):!*s) ? v:-1;
}
bool hex(const char* s,uint32_t& v) {
    unsigned n=0;
    v=0;
    for(;*s && *s!=']';s++,n++){
        char c=*s;
        if(c>='A'&&c<='F') c+='a'-'A';
        if(c>='a'&&c<='f') v=v*16+(c-'a'+10);
        else if(c>='0'&&c<='9') v=v*16+(c-'0');
        else return false;
    }
    if(!eq(s,"]")) return false;
    if(n==3) v=((v&0xf00)<<8 | (v&0xf0)<<4 | (v&15))*17;
    if(n==8) v=(v>>8)|(v<<24);
    else if(n==3||n==6) v|=0xff000000;
    else return false;
    return true;
}

struct Palette { const char* name; uint32_t colors[11]; };
const Palette palettes[] = {
    {"blue",{0xeff6ff,0xdbeafe,0xbfdbfe,0x93c5fd,0x60a5fa,0x3b82f6,0x2563eb,0x1d4ed8,0x1e40af,0x1e3a8a,0x172554}},
    {"gray",{0xf9fafb,0xf3f4f6,0xe5e7eb,0xd1d5db,0x9ca3af,0x6b7280,0x4b5563,0x374151,0x1f2937,0x111827,0x030712}},
    {"zinc",{0xfafafa,0xf4f4f5,0xe4e4e7,0xd4d4d8,0xa1a1aa,0x71717a,0x52525b,0x3f3f46,0x27272a,0x18181b,0x09090b}},
    {"slate",{0xf8fafc,0xf1f5f9,0xe2e8f0,0xcbd5e1,0x94a3b8,0x64748b,0x475569,0x334155,0x1e293b,0x0f172a,0x020617}},
    {"red",{0xfef2f2,0xfee2e2,0xfecaca,0xfca5a5,0xf87171,0xef4444,0xdc2626,0xb91c1c,0x991b1b,0x7f1d1d,0x450a0a}},
    {"green",{0xf0fdf4,0xdcfce7,0xbbf7d0,0x86efac,0x4ade80,0x22c55e,0x16a34a,0x15803d,0x166534,0x14532d,0x052e16}},
    {"emerald",{0xecfdf5,0xd1fae5,0xa7f3d0,0x6ee7b7,0x34d399,0x10b981,0x059669,0x047857,0x065f46,0x064e3b,0x022c22}},
    {"violet",{0xf5f3ff,0xede9fe,0xddd6fe,0xc4b5fd,0xa78bfa,0x8b5cf6,0x7c3aed,0x6d28d9,0x5b21b6,0x4c1d95,0x2e1065}},
    {"purple",{0xfaf5ff,0xf3e8ff,0xe9d5ff,0xd8b4fe,0xc084fc,0xa855f7,0x9333ea,0x7e22ce,0x6b21a8,0x581c87,0x3b0764}},
    {"amber",{0xfffbeb,0xfef3c7,0xfde68a,0xfcd34d,0xfbbf24,0xf59e0b,0xd97706,0xb45309,0x92400e,0x78350f,0x451a03}},
    {"sky",{0xf0f9ff,0xe0f2fe,0xbae6fd,0x7dd3fc,0x38bdf8,0x0ea5e9,0x0284c7,0x0369a1,0x075985,0x0c4a6e,0x082f49}},
    {"indigo",{0xeef2ff,0xe0e7ff,0xc7d2fe,0xa5b4fc,0x818cf8,0x6366f1,0x4f46e5,0x4338ca,0x3730a3,0x312e81,0x1e1b4b}}
};

bool color(char* s,StyleOp& op) {
    int alpha=100;
    if(char* slash=strchr(s,'/')) {
        *slash=0;
        const char* p=slash+1;
        alpha=digits(p);
        if(*p||alpha<0||alpha>100) return false;
    }
    uint32_t v=0xff000000;
    if(eq(s,"white")) v=0xffffffff;
    else if(eq(s,"transparent")) v=0;
    else if(prefix(s,"[#")) {
        if(!hex(s+2,v)) return false;
    } else if(!eq(s,"black")) {
        static const char* const roles[]={"surface","primary","secondary","accent","on-accent","line",
                                          "card","inset","brand","brand-fill","on-brand","border"};
        static const uint8_t ids[]={1,2,3,4,5,6,1,1,4,4,5,6};
        for(unsigned i=0;i<sizeof ids;i++)
            if(eq(s,roles[i])) op.semantic=ids[i];
        if(!op.semantic) {
            char* dash=strchr(s,'-');
            if(!dash) return false;
            *dash=0;
            const char* p=dash+1;
            int shade=digits(p);
            if(*p || (shade!=50 && shade!=950 && (shade<100||shade>900||shade%100))) return false;
            bool found=false;
            for(auto& pal:palettes) if(eq(s,pal.name)) {
                found=true;
                v|=pal.colors[shade==950?10:shade/100];
                break;
            }
            if(!found) return false;
        }
    }
    op.value=(v&0xffffff)|((((v>>24)*alpha+50)/100)<<24);
    return true;
}

struct Token { const char* name; Field field; int value; };
const Token tokens[]={
    {"grid",Columns,1},{"flex-1",Flex,1},{"flex-none",Flex,0},{"flex-row",Row,1},{"flex-col",Row,0},
    {"flex-wrap",Wrap,1},{"flex-nowrap",Wrap,0},
    {"items-start",Align,Style::Start},{"items-end",Align,Style::End},{"items-center",Align,Style::Center},
    {"items-stretch",Align,Style::Stretch},{"justify-start",Justify,Style::Start},
    {"justify-end",Justify,Style::End},{"justify-center",Justify,Style::Center},
    {"justify-between",Justify,Style::Between},{"justify-around",Justify,Style::Around},
    {"justify-evenly",Justify,Style::Evenly},{"absolute",Absolute,1},{"relative",Absolute,0},
    {"overflow-hidden",Overflow,1},{"overflow-visible",Overflow,0},
    {"text-left",Text,Style::Start},{"text-center",Text,Style::Center},{"text-right",Text,Style::End},
    {"text-xs",Size,12},{"text-sm",Size,14},{"text-base",Size,16},{"text-lg",Size,18},
    {"text-xl",Size,20},{"text-2xl",Size,24},{"text-3xl",Size,30},{"text-4xl",Size,36},
    {"text-5xl",Size,48},{"text-6xl",Size,60},{"font-normal",Bold,0},{"font-medium",Bold,0},
    {"font-semibold",Bold,1},{"font-bold",Bold,1},{"font-extrabold",Bold,1},
    {"rounded-none",Radius,0},{"rounded-sm",Radius,2},{"rounded",Radius,4},
    {"rounded-md",Radius,6},{"rounded-lg",Radius,8},{"rounded-xl",Radius,12},
    {"rounded-2xl",Radius,16},{"rounded-3xl",Radius,24},{"rounded-full",Radius,32767},
    {"border",Border,1},{"shadow-none",Shadow,0},{"shadow-sm",Shadow,2},{"shadow",Shadow,4},
    {"shadow-md",Shadow,6},{"shadow-lg",Shadow,10},{"shadow-xl",Shadow,16},{"shadow-2xl",Shadow,24},
    {"transition",Transition,150},{"transition-colors",Transition,150},{"transition-none",Duration,0},
    {"w-full",W,-2},{"h-full",H,-2}
};

template<class Sink> bool parseToken(char* s,Sink& sink) {
    StyleOp op={};
    while(char* c=strchr(s,':')) {
        *c=0;
        if(eq(s,"dark")) op.states|=Style::Dark;
        else if(eq(s,"hover")) op.states|=Style::Hover;
        else if(eq(s,"active")) op.states|=Style::Active;
        else if(eq(s,"focus")) op.states|=Style::Focus;
        else if(eq(s,"disabled")) op.states|=Style::Disabled;
        else {
            int bp=eq(s,"sm")?1:eq(s,"md")?2:eq(s,"lg")?3:eq(s,"xl")?4:eq(s,"2xl")?5:0;
            if(!bp) return false;
            if(bp>op.breakpoint) op.breakpoint=bp;
        }
        s=c+1;
    }
    auto emit=[&](int f,int v) {op.field=f; op.value=v; sink(op);};
    for(auto& t:tokens) if(eq(t.name,s)) { emit(t.field,t.value);return true; }
    if(*s=='p'||*s=='m') {
        int base=*s=='p'?PL:ML;
        const char* p=s+1;
        char side=*p=='-'?0:*p;
        if(side) p++;
        if(*p=='-') {
            int v=number(p+1,4);
            if(v<0 || (side && !strchr("xylrtb",side))) return false;
            if(!side||side=='x'||side=='l') emit(base,v);
            if(!side||side=='x'||side=='r') emit(base+1,v);
            if(!side||side=='y'||side=='t') emit(base+2,v);
            if(!side||side=='y'||side=='b') emit(base+3,v);
            return true;
        }
    }
    if(prefix(s,"grid-cols-")) {
        const char* p=s+10;
        int n=digits(p);
        if(*p||n<1||n>32) return false;
        emit(Columns,n);
        return true;
    }
    if(prefix(s,"size-")) {
        int n=number(s+5,4);
        if(n<0) return false;
        emit(W,n); emit(H,n);
        return true;
    }
    static const Token numeric[]={
        {"w-",W,4},{"h-",H,4},{"min-w-",MinW,4},{"min-h-",MinH,4},
        {"max-w-",MaxW,4},{"max-h-",MaxH,4},{"gap-",Gap,4},{"leading-",Leading,4},
        {"border-",Border,1},{"text-",Size,1},{"rounded-",Radius,1},
        {"opacity-",Opacity,1},{"duration-",Duration,1},{"flex-",Flex,1},
        {"top-",Top,4},{"bottom-",Bottom,4},{"left-",Left,4},{"right-",Right,4}
    };
    bool negative=*s=='-';
    if(negative) s++;
    for(auto& n:numeric) if(prefix(s,n.name)) {
        if(negative && n.field<Top) return false;
        int v=number(s+strlen(n.name),n.value);
        if(v<0) break;
        if((n.field==Opacity&&v>100)||(n.field==Size&&(v<1||v>128))) return false;
        emit(n.field,negative?-v:v);
        return true;
    }
    if(negative) return false;
    if(prefix(s,"bg-linear-to-")||prefix(s,"bg-gradient-to-")) {
        const char* d=s+(prefix(s,"bg-linear-to-")?13:15);
        static const char* const directions[]={"r","b","l","t","br","bl","tr","tl"};
        for(int i=0;i<8;i++) if(eq(d,directions[i])) {emit(Gradient,i); return true;}
        return false;
    }
    if(prefix(s,"from-")) {op.field=From;s+=5;}
    else if(prefix(s,"via-")) {op.field=Via;s+=4;}
    else if(prefix(s,"to-")) {op.field=To;s+=3;}
    else if(prefix(s,"bg-")) {op.field=Bg;s+=3;}
    else if(prefix(s,"text-")) {op.field=Fg;s+=5;}
    else if(prefix(s,"border-")) {op.field=Stroke;s+=7;}
    else return false;
    if(!color(s,op)) return false;
    sink(op);
    return true;
}

template<class Sink> bool parse(const char* s,Sink& sink) {
    bool ok=true;
    while(*s) {
        if((unsigned char)*s<=32) {s++; continue;}
        const char* start=s;
        while((unsigned char)*s>32) s++;
        char part[128];
        unsigned len=s-start;
        if(len>=sizeof part) {ok=false; continue;}
        memcpy(part,start,len);
        part[len]=0;
        if(!parseToken(part,sink)) ok=false;
    }
    return ok;
}

// Direct-mapped by content. Long lists bypass the cache; never retain caller strings.
struct Slot {
    char text[256];
    unsigned state, screen;
    StyleTheme theme;
    Style style;
};
Slot slots[64];
unsigned char busy;
}

// Interpolate in premultiplied alpha so transparent stops do not darken the hue.
uint32_t Style::gradientColor(int x,int y,int w,int h) const {
    if(!hasGradient() || w<1 || h<1) return hasBackground?background:0;
    auto fraction=[](int pos,int size) -> unsigned {
        if(pos<=0 || size==1) return 0;
        if(pos>=size-1) return 256;
        return (uint64_t)pos*256/(size-1);
    };
    unsigned t;
    if(gradient==Right || gradient==Left) {
        t=fraction(x,w);
        if(gradient==Left) t=256-t;
    } else if(gradient==Down || gradient==Up) {
        t=fraction(y,h);
        if(gradient==Up) t=256-t;
    } else {
        unsigned u=fraction(x,w), v=fraction(y,h);
        if(gradient==DownLeft || gradient==UpLeft) u=256-u;
        if(gradient==UpLeft || gradient==UpRight) v=256-v;
        t=w==1?v:h==1?u:(u+v)/2;
    }
    uint32_t a=from, b=to;
    if(hasVia) {
        if(t<128) { b=via; t*=2; }
        else { a=via; t=(t-128)*2; }
    }
    if(t==0) return a;
    if(t==256) return b;
    unsigned wa=(a>>24)*(256-t), wb=(b>>24)*t, sum=wa+wb;
    if(!sum) return 0;
    if((a>>24)==(b>>24)) {wa=256-t; wb=t; sum=256;}
    uint32_t value=((((a>>24)*(256-t)+(b>>24)*t)+128)>>8)<<24;
    for(int shift=0;shift<=16;shift+=8) {
        unsigned mix=((a>>shift)&255)*wa+((b>>shift)&255)*wb;
        value|=((mix+sum/2)/sum)<<shift;
    }
    return value;
}

void Style::clearCache() {
    if(__atomic_test_and_set(&busy,__ATOMIC_ACQUIRE)) return;
    for(auto& s:slots) s.text[0]=0;
    __atomic_clear(&busy,__ATOMIC_RELEASE);
}

Style Style::resolve(const char* classes,unsigned state,int viewport,const StyleTheme* theme) {
    unsigned screen=bucket(viewport);
    StyleTheme t=theme?*theme:StyleTheme::defaults(state&Dark);
    if(!classes || !*classes) return Builder(state,screen,t).result;
    unsigned hash=2166136261u, len=0;
    while(len<sizeof slots[0].text && classes[len])
        hash=(hash^(unsigned char)classes[len++])*16777619u;
    Slot& slot=slots[(hash+state*13+screen)%64];
    bool cache=len<sizeof slot.text;
    if(cache && !__atomic_test_and_set(&busy,__ATOMIC_ACQUIRE)) {
        if(slot.state==state && slot.screen==screen && !memcmp(&slot.theme,&t,sizeof t) &&
           eq(slot.text,classes)) {
            Style value=slot.style;
            __atomic_clear(&busy,__ATOMIC_RELEASE);
            return value;
        }
        __atomic_clear(&busy,__ATOMIC_RELEASE);
    }
    Builder b(state,screen,t);
    parse(classes,b);
    if(cache && !__atomic_test_and_set(&busy,__ATOMIC_ACQUIRE)) {
        memcpy(slot.text,classes,len+1);
        slot.state=state;
        slot.screen=screen;
        slot.theme=t;
        slot.style=b.result;
        __atomic_clear(&busy,__ATOMIC_RELEASE);
    }
    return b.result;
}

Style Style::resolve(const StyleProgram& program,unsigned state,int viewport,const StyleTheme* theme) {
    Builder b(state,bucket(viewport),theme?*theme:StyleTheme::defaults(state&Dark));
    if(program.ops) for(unsigned i=0;i<program.count;i++) b(program.ops[i]);
    return b.result;
}

#ifdef EWOK_STYLE_COMPILER
bool compileStyle(const char* classes,void (*emit)(StyleOp)) {
    return parse(classes,emit);
}
#endif
}
