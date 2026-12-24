// c++ -std=c++14 -fsanitize=address,undefined -g tests/p26-grid.cpp -o /tmp/grid && /tmp/grid
#include "../../../libs/widget++/include/Widget/TerminalGrid.h"
#include <cassert>
#include <cstdio>
#include <string>
using Ewok::TerminalGrid;
using Grid=TerminalGrid;

static std::string text(const Grid &g) {
    std::string result(g.rows()*(8*g.cols()+1)+1,' ');
    result.resize(g.copy(&result[0]));
    return result;
}

int main() {
    Grid t;
    auto feed=[&](const char *s){ t.feed(s,strlen(s)); };
    assert(!t.resize(0,1) && !t.resize(1,321));
    assert(t.resize(3,10));
    const std::string unicode=u8"Aé中🙂e\u0301";
    for(char c:unicode)t.feed(&c,1);
    assert(text(t)==unicode && t.x()==7);
    t.select(5,0,3,0);
    assert(text(t)==u8"中🙂");
    int selected=0;
    t.paint([&](int y,int x,int w,const char *,Grid::Ink ink) {
        if(ink.flags&Grid::Selected) {
            assert(!y && (x==2 || x==4) && w==2 && (ink.flags&Grid::Wide));
            ++selected;
        }
        return true;
    });
    assert(selected==2);
    feed("\r\033[2K中\b\bA\nB");
    assert(text(t)=="A\nB");
    feed("\033[20l\nZ");
    assert(text(t)=="A\nB\n Z");
    t.clear();
    feed("\033[31;1mA\033[38;5;196;48;2;4;5;6;4;7mB\033[0mC");
    const Grid::Cell *p=t.visible(0);
    assert(p[0].ink.fg==0x1e4505a && p[0].ink.flags==Grid::Bold);
    assert(p[1].ink.fg==0x1ff0000 && p[1].ink.bg==0x1040506 && p[1].ink.flags==7);
    assert(!p[2].ink.fg && !p[2].ink.bg && !p[2].ink.flags);
    feed("\033[?1;25;2004h\033[?25l\033[?1049hX");
    assert(!t.cursor() && t.application() && t.bracketed() && text(t)=="X");
    assert(t.resize(4,12));
    feed("\033[?1049l\033[?25h");
    assert(t.cursor() && text(t)=="ABC" && t.x()==3);
    feed("\033[1;2H\033[P\033[1@Y\0337\033[2;1HWorld\0338!");
    assert(text(t)=="AY!\nWorld");
    feed("\033[H\033[2Jabc\033]0;ignored\007d\033Pignored\033\\f");
    assert(text(t)=="abcdf");
    t.clear();
    assert(t.resize(2,4));
    feed("ab中\b\bY");
    assert(text(t)=="abY");
    t.clear();
    feed("abcde\b\bZ");
    assert(text(t)=="abcZe");
    t.clear();
    feed("abcde\nx");
    assert(t.history()==1 && text(t)=="e\nx");
    t.scroll(INT32_MAX);
    assert(!t.cursor() && text(t)=="abcde");
    t.scroll(INT32_MIN);
    assert(t.cursor() && t.offset()==0);
    t.clear();
    for(int i=0;i<300;i++)feed("A\n");
    assert(t.history()==256 && text(t)=="A");
    assert(t.resize(4,5) && t.history()==254);
    feed("\033[3J");
    assert(!t.history());
    t.clear();
    feed("AAA\nBBB\nCCC\nDDD\033[2;3r\033[3;1H\n");
    assert(text(t)=="AAA\nCCC\n\nDDD");
    feed("\033M\033M");
    assert(text(t)=="AAA\n\nCCC\nDDD");
    t.clear();
    feed("ab中");
    assert(t.resize(1,3) && text(t)=="ab");
    t.clear();
    assert(t.resize(3,16));
    feed("A中BC🙂D");
    assert(t.x()==8);
    assert(t.resize(3,6) && text(t)=="A中BC");
    t.select(0,0,5,0);
    assert(text(t)=="A中BC");
    assert(t.resize(3,2) && !t.selected() && text(t)=="A");
    assert(t.resize(3,16) && text(t)=="A中BC🙂D" && t.x()==8);
    assert(t.resize(3,6));
    feed("\rQ");
    assert(t.resize(3,16) && text(t)=="Q中BC🙂D" && t.x()==1);
    assert(t.resize(3,6));
    feed("\033[6GX");
    assert(t.resize(3,16) && text(t)=="Q中BCX D");
    assert(t.resize(3,4));
    feed("\033[2K");
    assert(t.resize(3,16) && text(t).empty());
    feed("\rfull width");
    assert(t.resize(2,4));
    t.clear();
    assert(t.resize(3,16) && text(t).empty());
    feed("a long line\nb\nc\nd");
    assert(t.resize(3,3));
    t.scroll(1);
    assert(text(t)=="a l\nb\nc");
    assert(t.resize(3,16) && text(t)=="a long line\nb\nc");
    t.clear();
    feed("\xf0\x9f\x91\r\x80Z");
    assert(text(t)==u8"�Z");
    // Mix partial control sequences, extreme sizes and stale selections.
    static const char *tokens[]={"\033[?1049h","\033[?1049l","\033[;r","\033[9999999@","\033[123P","\033[2J","\033[0M",
        "\033[5K","\033[4;4H","\033[1;3r","\033[2S","\033[3T","\033[4X","\033[5L","\n","\033M","中🙂","a","\x80","\xf1","\033[","\033[?7l","\033[?7h"};
    for(int step=0;step<18000;step++) {
        if(step%41==0)assert(t.resize(1+rand()%8,1+rand()%16));
        if(step%23==0)t.scroll(rand()%21-10);
        feed(tokens[rand()%(sizeof(tokens)/sizeof(*tokens))]);
        assert(t.x()>=0 && t.x()<t.cols() && t.y()>=0 && t.y()<t.rows());
        t.select(-16,12,rand()%32,-1);
        text(t);
        for(int y=0;y<t.rows();y++)for(int x=0;x<t.cols();x++) {
            auto row=t.visible(y);
            if(row[x].ink.flags&Grid::Wide)assert(x+1<t.cols() && (row[x+1].ink.flags&Grid::Tail));
            if(row[x].ink.flags&Grid::Tail)assert(x && (row[x-1].ink.flags&Grid::Wide));
        }
        assert(t.paint([&](int y,int x,int w,const char *s,Grid::Ink) {
            assert(y>=0 && y<t.rows() && x>=0 && w>0 && x+w<=t.cols() && *s);
            return true;
        }));
    }
    puts("PASS P26 incremental UTF-8, VT, colours, wide selection, scroll regions, history, resize and 18000 mixed edits");
}
