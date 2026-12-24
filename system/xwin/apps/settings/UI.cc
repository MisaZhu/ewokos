#include "UI.h"
#include <font/font.h>
using Ewok::Style;

grect_t UI::rect(int x,int y,int w,int h) const {
    return {left+px(x),top+px(y),px(w),px(h)};
}

unsigned UI::state(const grect_t& r) const {
    if(mx<r.x || my<r.y || mx>=r.x+r.w || my>=r.y+r.h) return 0;
    return Style::Hover | (pressed ? Style::Active : 0);
}

void UI::paint(const grect_t& r,const char* classes,int radius,unsigned flags) {
    grect_t visible=r;
    if(!grect_insect(&g->clip,&visible)) return;
    const Style s=Style::resolve(classes,flags);
    int rad=px(radius ? radius : s.radius>0 ? s.radius : 0);
    if(rad>r.h/2) rad=r.h/2;
    if(rad>r.w/2) rad=r.w/2;
    int b=s.borderWidth>0 && s.hasBorderColor ? px(s.borderWidth) : 0;
    if(b) graph_fill_round(g,r.x,r.y,r.w,r.h,rad,s.borderColor);
    if(s.hasBackground) {
        if(rad>b) graph_fill_round(g,r.x+b,r.y+b,r.w-2*b,r.h-2*b,rad-b,s.background);
        else graph_fill_rect(g,r.x+b,r.y+b,r.w-2*b,r.h-2*b,s.background);
    }
}

void UI::box(int x,int y,int w,int h,const char* classes,int radius) {
    paint(rect(x,y,w,h),classes,radius,0);
}

void UI::hit(const char* action,int x,int y,int w,int h,const char* cls,int radius) {
    grect_t r=rect(x,y,w,h), visible=r;
    if(!grect_insect(&g->clip,&visible)) return;
    targets.push_back({visible,action});
    if(cls) paint(r,cls,radius,state(visible));
}

void UI::label(const char* text,int x,int cy,int w,int size,const char* cls,const char* align) {
    if(!text || !*text || w<=0) return;
    grect_t r=rect(x,cy-size,w,size*2), visible=r;
    if(!grect_insect(&g->clip,&visible)) return;
    const Style s=Style::resolve(cls);
    font_t* face=font;
    for(const unsigned char* p=(const unsigned char*)text;*p;p++) {
        if(*p<128) continue;
        static font_t* cn=font_new("system-cn",false);
        if(cn) face=cn;
        break;
    }
    uint32_t tw=0,th=0;
    font_text_size(text,face,px(size),&tw,&th);
    std::string fitted;
    if(int(tw)>r.w) {
        // Bound the search and never split a UTF-8 codepoint.
        size_t lo=0,hi=strlen(text);
        while(lo<hi) {
            size_t mid=(lo+hi+1)/2, end=mid;
            while(end && (text[end]&0xc0)==0x80) --end;
            fitted=std::string(text,end)+"…";
            font_text_size(fitted.c_str(),face,px(size),&tw,&th);
            if(int(tw)>r.w) hi=mid-1;
            else lo=mid;
        }
        while(lo && (text[lo]&0xc0)==0x80) --lo;
        fitted=std::string(text,lo)+"…";
        text=fitted.c_str();
    }
    const unsigned a=FONT_ALIGN_V_CENTER | (!strcmp(align,"center") ? FONT_ALIGN_H_CENTER :
                                           !strcmp(align,"right") ? FONT_ALIGN_RIGHT : FONT_ALIGN_LEFT);
    const grect_t old=g->clip;
    g->clip=visible;
    const unsigned color=s.hasColor ? s.color : 0xff29292d;
    graph_draw_text_font_align(g,r.x,r.y,r.w,r.h,text,face,px(size),color,a);
    if(s.bold>0) graph_draw_text_font_align(g,r.x+1,r.y,r.w,r.h,text,face,px(size),color,a);
    g->clip=old;
}

void UI::button(const char* title,const char* action,int x,int cy,int w) {
    hit(action,x,cy-13,w,26,"bg-[#e7e7e9] hover:bg-[#dcdce0] active:bg-[#cfcfd4]",6);
    int size=13;
    for(;size>11;--size) {
        uint32_t tw=0,th=0;
        font_text_size(title,font,px(size),&tw,&th);
        if(int(tw)<=px(w-8)) break;
    }
    label(title,x+3,cy,w-6,size,"text-[#27272a]","center");
}

void UI::control(bool checked,const char* action,int x,int cy) {
    hit(action,x,cy-11,44,22,checked?"bg-[#007aff] active:bg-[#0063da]":"bg-[#c5c5ca] active:bg-[#aeafb3]",11);
    box(x+(checked?24:2),cy-9,18,18,"bg-white",9);
}
