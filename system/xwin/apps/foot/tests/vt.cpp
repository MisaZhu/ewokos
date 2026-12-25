#include "../FootGrid.h"
#include <cassert>
#include <cstdio>
#include <string>

using Ewok::FootGrid;

static std::string text(const FootGrid &grid) {
    std::string result(grid.rows()*(8*grid.cols()+1)+1, ' ');
    result.resize(grid.copy(&result[0]));
    return result;
}

int main() {
    FootGrid grid;
    assert(grid.resize(4,20));
    auto send=[&](const std::string &s) {
        // PTY reads can stop between any two bytes.
        for(char c:s)grid.feed(&c,1);
    };

    send("\033[38:2::255:128:0mX\033[4b\033[0m");
    assert(text(grid)=="XXXXX");
    for(int i=0;i<5;i++)assert(grid.visible(0)[i].ink.fg==0x1ff8000);
    send("\033[38:5:1;48:2:12:34:56;4:3mY\033[4:0mZ");
    assert(grid.visible(0)[5].ink.fg==0x1f62b5a);
    assert(grid.visible(0)[5].ink.bg==0x10c2238);
    assert(grid.visible(0)[5].ink.flags==FootGrid::Underline);
    assert(grid.visible(0)[6].ink.flags==0);

    send("\033c\033(0lqk\033(B\033)0\016x\017x");
    assert(text(grid)==u8"┌─┐│x");
    send("\033=\033[?1;2004h");
    assert(grid.keypad() && grid.application() && grid.bracketed());
    send("\033>\033[?1;2004l");
    assert(!grid.keypad() && !grid.application() && !grid.bracketed());
    send("\033c\033[3g\033[5G\033H\r\tX\033[ZY");
    assert(text(grid)=="    Y");
    send("\033c\033[2;3r\033[?6h\033[1;1HA\033[999;1HB");
    assert(text(grid)=="\nA\nB");
    send("\033cAB\r\033[4h中\033[4l");
    assert(text(grid)==u8"中AB");
    send("\033cA\033]52;c;ignored\033\\B\033Pqignored\033\\C\033_APC\033\\D");
    assert(text(grid)=="ABCD");
    send("\033c\033[33\030X\033[1"+std::string(24,';')+"31mY");
    assert(text(grid)=="XY" && !grid.visible(0)[0].ink.fg && !grid.visible(0)[1].ink.fg);
    send("\033c\xe0\x80\x80\xed\xa0\x80\xf4\x90\x80\x80");
    assert(text(grid)==u8"���");
    send("\033c\033#8");
    for(int y=0;y<grid.rows();y++)
        for(int x=0;x<grid.cols();x++)assert(grid.visible(y)[x].code=='E');
    puts("PASS foot VT, REP, colon SGR, charset shifts, keypad, tabs, margins, IRM, strings and UTF-8");
}
