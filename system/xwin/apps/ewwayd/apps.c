#include "wire.h"
#include "apps.h"
#include "theme-ink.h"
#include "dpi-prefs.h"
#include "session-query.h"
#include "typography.h"
#include <ewoksys/klog.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

static font_t *font,*medium,*chinese,*regular_cn;
static int calc,selected;
static char text[2048];
static size_t cursor;
static int width,height;
/* Preserve the session profile across resizes. Only the local layout
 * contracts when a tile no longer fits its minimum logical content. */
static int density=100;
static int px(int value) { return (value*density+99)/100; }
static int text_px(int value) { return (value*density*dpi_font()+5000)/10000; }
static ew_theme_t theme={
    .bg=0xfffffefa,.surface=0xfffff1cb,.ink=0xff253650,.focus=0xff315fa9,
    .muted=0xff678099,.selection=0xffd5e9ff,.cursor=0xff315fa9,.radius=9,
    .accent=0xff395ea0,.on_accent=0xffffffff,.gap=8
};
void app_theme(const ew_theme_t *value) {
    theme=*value;
    klog("P16_APP key=%s id=%u preview=%u bg=%x\n",calc?"calc":"notes",theme.id,theme.preview,theme.bg);
}

static const char keys[]="789/456*123-C0=+";

static void label(graph_t *g,int x,int y,const char *str,int size,word color) {
    if(font) graph_draw_text_font(g,x,y,str,font,size,color);
}

static void heading(graph_t *g,int x,int y,const char *str,int size,word color) {
    if(medium) graph_draw_text_font(g,x,y,str,medium,size,color);
    else label(g,x,y,str,size,color);
}

const char *app_init(const char *name,unsigned *w,unsigned *h) {
    calc=!strcmp(name,"calc");
    if(!calc && strcmp(name,"notes")) return NULL;
#ifndef EWWAYD_LEGACY
#ifndef EWWAYD_GK_NATIVE
    if(dpi_selector())
#endif
    {
        int profile=0;
        unsigned reply=0;
        if(!session_query(DPI_QUERY,&profile,&reply) && reply==DPI_QUERY && dpi_valid(profile)) {
            ew_dpi_profile=profile;
            klog("P16_NATIVE key=%s scale=%d font=%d\n",name,dpi_scale(),dpi_font());
        }
    }
#endif
    font=font_new("Roboto-Regular",true);
    medium=font_new("Roboto-Medium",true);
    if(!calc) regular_cn=wl_body_cn();
    if(!calc) chinese=font_new("system-cn",false);
    *w=dp(calc ? 320:560);
    *h=dp(calc ? 428:400);
    return calc ? "Calculator":"Notes";
}

const char *app_copy(void) { return text; }
void app_paste(const char *s) {
    size_t len=strlen(s);
    if(!len || (!selected && len+strlen(text)>=sizeof(text)) || len>=sizeof(text)) return;
    if(calc && (len>24 || strspn(s,"0123456789.+-*/")!=len)) return;
    if(selected || calc) {
        selected=0;
        text[0]=0;
        cursor=0;
    }
    memmove(text+cursor+len,text+cursor,strlen(text+cursor)+1);
    memcpy(text+cursor,s,len);
    cursor+=len;
}

static int calculate(char key) {
    if(key=='C') { text[0]=0; return APP_DIRTY; }
    if(key=='=') {
        char *op,*end;
        double a=strtod(text,&op);
        if(op==text || !*op || !strchr("+-*/",*op)) return APP_IDLE;
        double b=strtod(op+1,&end);
        if(end==op+1 || *end) return APP_IDLE;
        if(*op=='/' && b==0) strcpy(text,"Error");
        else {
            double result=*op=='+' ? a+b:*op=='-' ? a-b:*op=='*' ? a*b:a/b;
            snprintf(text,sizeof(text),"%.10g",result);
        }
        klog("CALC_RESULT\n");
        return APP_DIRTY;
    }
    if(!key || !strchr("0123456789.+-*/",key)) return APP_IDLE;
    if(!strcmp(text,"Error")) text[0]=0;
    size_t len=strlen(text);
    if(len<24) { text[len]=key; text[len+1]=0; }
    return APP_DIRTY;
}

static char translated(unsigned code,int shift) {
    static const char plain[128]={
        [2]='1','2','3','4','5','6','7','8','9','0','-','=',
        [16]='q','w','e','r','t','y','u','i','o','p','[',']','\n',
        [30]='a','s','d','f','g','h','j','k','l',';','\'','`',
        [43]='\\','z','x','c','v','b','n','m',',','.','/',[55]='*',[57]=' ',
        [74]='-',[78]='+',[96]='\n',[98]='/'
    };
    static const char lower[]="1234567890-=[];'`\\,./";
    static const char upper[]="!@#$%^&*()_+{}:\"~|<>?";
    if(code>=128 || !plain[code]) return 0;
    char ch=plain[code];
    if(!shift) return ch;
    const char *p=strchr(lower,ch);
    if(p) return upper[p-lower];
    return ch>='a' && ch<='z' ? ch-'a'+'A':ch;
}

int app_key(unsigned code,unsigned mods,int text_input) {
    if(mods&4) {
        if(code==46) return APP_COPY;
        if(code==47) return APP_PASTE;
        if(!calc && code==30) { selected=*text!=0; return APP_DIRTY; }
        return APP_IDLE;
    }
    if(mods&(8|64)) return APP_IDLE;
    char ch=translated(code,mods&1);
    if(calc) {
        if(code==14) { if(*text) text[strlen(text)-1]=0; return APP_DIRTY; }
        return calculate(ch=='\n' ? '=':code==1 ? 'C':ch);
    }
    if(code==14 && selected) { text[0]=0; cursor=0; }
    else if(code==14 || code==105) {
        size_t old=cursor;
        if(cursor) --cursor;
        while(cursor && (text[cursor]&0xc0)==0x80) --cursor;
        if(code==14) memmove(text+cursor,text+old,strlen(text+old)+1);
    } else if(code==106) {
        if(text[cursor]) ++cursor;
        while((text[cursor]&0xc0)==0x80) ++cursor;
    } else if(code==102) cursor=0;
    else if(code==107) cursor=strlen(text);
    else if(ch && (!text_input || ch=='\n')) app_paste((char[]){ch,0});
    else return APP_IDLE;
    selected=0;
    return APP_DIRTY;
}

int app_click(int x,int y) {
    if(!calc) {
        if(y<px(52) && x>=width-px(156) && x<width-px(84)) return APP_COPY;
        if(y<px(52) && x>=width-px(84)) return APP_PASTE;
        selected=0;
        cursor=strlen(text);
        return APP_DIRTY;
    }
    if(width<128 || height<212) return APP_IDLE;
    int left=px(12),top=px(110),w=width-2*left,h=height-top-left;
    if(x<left || x>=left+w || y<top || y>=top+h) return APP_IDLE;
    int row=(y-top)*4/h,col=(x-left)*4/w;
    return calculate(keys[row*4+col]);
}

static void draw_calc(graph_t *g) {
    graph_clear(g,theme.bg);
    if(width<128 || height<212 || !font) return;
    heading(g,px(18),px(14),"CALCULATOR",text_px(13),theme.muted);
    graph_draw_text_font_align(g,px(16),px(40),width-2*px(16),px(56),*text ? text:"0",font,
        text_px(strlen(text)>12 ? 17:32),theme.ink,FONT_ALIGN_RIGHT|FONT_ALIGN_V_CENTER);
    int left=px(12),top=px(110),w=width-2*left,h=height-top-left;
    int inset=px(theme.gap)/4;
    for(int i=0;i<16;i++) {
        int col=i%4,row=i/4;
        int x=left+(w*col+3)/4+inset,y=top+(h*row+3)/4+inset;
        int cw=left+(w*(col+1)+3)/4-inset-x,ch=top+(h*(row+1)+3)/4-inset-y;
        int primary=i==14 || col==3;
        int size=text_px(24);
        if(size>ch) size=ch;
        if(size>cw) size=cw;
        int radius=px(theme.radius);
        if(radius>ch/2) radius=ch/2;
        if(radius>cw/2) radius=cw/2;
        graph_fill_round(g,x,y,cw,ch,radius,primary ? theme.accent:theme.surface);
        graph_draw_text_font_align(g,x,y,cw,ch,(char[]){keys[i],0},medium ? medium:font,size,
                                   primary ? theme.on_accent:theme.ink,FONT_ALIGN_CENTER);
    }
}

/* A compact version of the smile on the keyboard, aligned to the
 * editor's 18-pixel glyphs. Its UTF-8 bytes stay intact in text[]. */
static void draw_smile(graph_t *g,int x,int y) {
    int cx=x+text_px(10),cy=y+text_px(10);
    graph_fill_circle(g,cx,cy,text_px(9),0xffffbd42);
    graph_fill_circle(g,cx-text_px(3),cy-text_px(2),px(1),0xff253650);
    graph_fill_circle(g,cx+text_px(3),cy-text_px(2),px(1),0xff253650);
    graph_fill_rect(g,cx-text_px(3),cy+text_px(4),text_px(7),px(1),0xff253650);
    graph_fill_rect(g,cx-text_px(4),cy+text_px(2),px(1),text_px(2),0xff253650);
    graph_fill_rect(g,cx+text_px(4),cy+text_px(2),px(1),text_px(2),0xff253650);
}

/* Keep the caret visible while wrapping on UTF-8 boundaries. */
static void draw_notes(graph_t *g) {
    graph_clear(g,theme.bg);
    if(width<192 || height<128) return;
    int size=text_px(18),line=size+px(8);
    graph_fill_rect(g,0,0,width,px(52),theme.surface);
    if(width>=px(176)+text_px(56)) heading(g,px(20),px(14),"Notes",size,theme.ink);
    heading(g,width-px(148),px(16),"Copy",text_px(15),theme.focus);
    heading(g,width-px(78),px(16),"Paste",text_px(15),theme.focus);
    if(width>=text_px(168) && height>=px(106)+line)
        label(g,px(18),height-px(26),"Ctrl + Space    Pinyin",text_px(14),theme.muted);
    if(!*text) label(g,px(26),px(72),"Start typing...",size,theme.muted);
    if(!font) return;
    int lines=(height-px(106))/line;
    if(lines<1) lines=1;
    size_t at=0,first=0;
    for(int pass=0;pass<2;pass++) {
        int row=0,x=px(22);
        for(at=0;;) {
            size_t start=at;
            if(text[at]) ++at;
            while((text[at]&0xc0)==0x80) ++at;
            char glyph[16]={0};
            int smile=0;
            const unsigned char *p=(const unsigned char*)text+start;
            /* The bitmap renderer consumes UTF-16 code units independently.
             * Keep the original UTF-8 in the editor and clipboard. */
            if(at-start==4 && p[0]>=0xf0 && p[0]<=0xf4) {
                unsigned cp=((p[0]&7)<<18)|((p[1]&63)<<12)|((p[2]&63)<<6)|(p[3]&63);
                smile=cp==0x1f642;
                if(!smile) snprintf(glyph,sizeof(glyph),"[U+%X]",cp);
            } else if(at-start<=3) memcpy(glyph,p,at-start);
            unsigned w=smile ? text_px(21):0,h=0;
            font_t *face=theme.font && medium ? medium:font;
            if(at-start==3) {
                const char *s=glyph;
                font_t *cn=wl_cn_pick(regular_cn,chinese,next_codepoint(&s));
                if(cn) face=cn;
            }
            if(*glyph && *glyph!='\n') font_text_size(glyph,face,size,&w,&h);
            if(x+(int)w>=width-px(18)) { row++; x=px(22); }
            if(pass==0 && start==cursor) {
                first=row>=lines ? (size_t)(row-lines+1):0;
                break;
            }
            int y=px(72)+(row-(int)first)*line;
            if(pass && row>=(int)first && row<(int)first+lines) {
                if(selected && w) graph_fill_rect(g,x,y,w,line-px(2),theme.selection);
                if(!selected && start==cursor) graph_fill_rect(g,x-px(1),y,px(2),line-px(3),theme.focus);
                if(smile) draw_smile(g,x,y);
                else if(*glyph && *glyph!='\n')
                    graph_draw_text_font(g,x,y+baseline_shift(font,face,size),glyph,face,size,selected ? ew_selection_ink(&theme):theme.ink);
            }
            if(!text[start]) break;
            if(*glyph=='\n') { row++; x=px(22); } else x+=w;
        }
    }
}

void app_draw(graph_t *g) {
    width=g->w;
    height=g->h;
    density=dpi_scale();
    int fit_w=width*100/(calc ? 192:224);
    int fit_h=height*100/(calc ? 266:146);
    if(density>fit_w) density=fit_w;
    if(density>fit_h) density=fit_h;
    if(density<100) density=100;
    if(calc) draw_calc(g);
    else draw_notes(g);
}
