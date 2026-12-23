#include "wire.h"
#include "apps.h"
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
static const word ink=0xff253650,blue=0xff315fa9;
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
    font=font_new("Roboto-Regular",true);
    medium=font_new("Roboto-Medium",true);
    if(!calc) regular_cn=wl_body_cn();
    if(!calc) chinese=font_new("system-cn",false);
    *w=calc ? 320:560;
    *h=calc ? 428:400;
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
        if(y<52 && x>=width-156 && x<width-84) return APP_COPY;
        if(y<52 && x>=width-84) return APP_PASTE;
        selected=0;
        cursor=strlen(text);
        return APP_DIRTY;
    }
    if(x<12 || x>=width-12 || y<110 || y>=height-12 || height<=122) return APP_IDLE;
    int row=(y-110)*4/(height-122),col=(x-12)*4/(width-24);
    return calculate(keys[row*4+col]);
}

static void draw_calc(graph_t *g) {
    graph_clear(g,0xff182840);
    if(width<128 || height<212 || !font) return;
    heading(g,18,14,"CALCULATOR",13,0xff8fc4ee);
    graph_draw_text_font_align(g,16,40,width-32,56,*text ? text:"0",font,
        strlen(text)>12 ? 17:32,0xffffffff,FONT_ALIGN_RIGHT|FONT_ALIGN_V_CENTER);
    int w=(width-24)/4,h=(height-122)/4;
    for(int i=0;i<16;i++) {
        int x=14+i%4*w,y=112+i/4*h;
        graph_fill_round(g,x,y,w-4,h-4,9,i==14 ? 0xff148b81:i%4==3 ? 0xff395ea0:0xff2b405d);
        graph_draw_text_font_align(g,x,y,w-4,h-4,(char[]){keys[i],0},medium ? medium:font,24,
                                   0xffffffff,FONT_ALIGN_CENTER);
    }
}

/* A compact version of the smile on the keyboard, aligned to the
 * editor's 18-pixel glyphs. Its UTF-8 bytes stay intact in text[]. */
static void draw_smile(graph_t *g,int x,int y) {
    int cx=x+10,cy=y+10;
    graph_fill_circle(g,cx,cy,9,0xffffbd42);
    graph_fill_circle(g,cx-3,cy-2,1,ink);
    graph_fill_circle(g,cx+3,cy-2,1,ink);
    graph_fill_rect(g,cx-3,cy+4,7,1,ink);
    graph_fill_rect(g,cx-4,cy+2,1,2,ink);
    graph_fill_rect(g,cx+4,cy+2,1,2,ink);
}

/* Keep the caret visible while wrapping on UTF-8 boundaries. */
static void draw_notes(graph_t *g) {
    graph_clear(g,0xfffffefa);
    if(width<192 || height<128) return;
    graph_fill_rect(g,0,0,width,52,0xfffff1cb);
    if(width>=232) heading(g,20,14,"Notes",18,ink);
    heading(g,width-148,16,"Copy",15,blue);
    heading(g,width-78,16,"Paste",15,blue);
    label(g,18,height-26,"Ctrl + Space    Pinyin",14,0xff678099);
    if(!*text) label(g,26,72,"Start typing...",18,0xff8793a0);
    if(!font) return;
    int lines=(height-106)/26;
    size_t at=0,first=0;
    for(int pass=0;pass<2;pass++) {
        int row=0,x=22;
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
            unsigned w=smile ? 21:0,h=0;
            font_t *face=font;
            if(at-start==3) {
                const char *s=glyph;
                font_t *cn=wl_cn_pick(regular_cn,chinese,next_codepoint(&s));
                if(cn) face=cn;
            }
            if(*glyph && *glyph!='\n') font_text_size(glyph,face,18,&w,&h);
            if(x+(int)w>=width-18) { row++; x=22; }
            if(pass==0 && start==cursor) {
                first=row>=lines ? (size_t)(row-lines+1):0;
                break;
            }
            int y=72+(row-(int)first)*26;
            if(pass && row>=(int)first && row<(int)first+lines) {
                if(selected && w) graph_fill_rect(g,x,y,w,24,0xffd5e9ff);
                if(!selected && start==cursor) graph_fill_rect(g,x-1,y,2,23,blue);
                if(smile) draw_smile(g,x,y);
                else if(*glyph && *glyph!='\n')
                    graph_draw_text_font(g,x,y+baseline_shift(font,face,18),glyph,face,18,ink);
            }
            if(!text[start]) break;
            if(*glyph=='\n') { row++; x=22; } else x+=w;
        }
    }
}

void app_draw(graph_t *g) {
    width=g->w;
    height=g->h;
    if(calc) draw_calc(g);
    else draw_notes(g);
}
