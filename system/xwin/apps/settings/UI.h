#pragma once
#include <Widget/Widget.h>
#include <vector>
#include <string>

// One frame of a scrollable panel. Page code works in logical pixels.
struct Target {
    grect_t rect;
    std::string action;
};

class UI {
    grect_t rect(int x,int y,int w,int h) const;
    unsigned state(const grect_t& r) const;
    void paint(const grect_t& r,const char* classes,int radius,unsigned flags);
public:
    graph_t* g;
    font_t* font;
    double scale;
    int left,top,mx,my;
    bool pressed;
    std::vector<Target>& targets;
    int px(int n) const {return int(n*scale+(n<0?-.5:.5));}
    void box(int x,int y,int w,int h,const char* classes,int radius=0);
    void label(const char* text,int x,int cy,int w,int size=14,const char* cls="text-[#29292d]",const char* align="left");
    void icon(const char* key,int x,int cy,int size,const char* color=nullptr);
    void button(const char* title,const char* action,int x,int cy,int w);
    void control(bool checked,const char* action,int x,int cy);
    void hit(const char* action,int x,int y,int w,int h,
             const char* cls="hover:bg-[#ededf0] active:bg-[#dfdfe3]",int radius=0);
};

int renderPage(UI& ui,const char* id,int W);
void pageAction(const char* action);
void pageEnter(const char* id);
bool pageTick();
