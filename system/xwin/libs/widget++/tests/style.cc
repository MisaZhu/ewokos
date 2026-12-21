#include <Widget/Style.h>
#include <assert.h>
#include <string.h>
#include "SaveButton.h"

using namespace Ewok;

int main() {
    Style s=Style::resolve("p-4 px-2.5 pt-[7px] ml-1 gap-0.5 w-full h-[31px] rounded-xl");
    assert(s.paddingLeft==10 && s.paddingRight==10 && s.paddingTop==7 && s.paddingBottom==16);
    assert(s.marginLeft==4 && s.gap==2 && s.width==-2 && s.height==31 && s.radius==12);
    s=Style::resolve("absolute -right-20 -top-24 overflow-hidden size-5");
    assert(s.absolute==1 && s.right==-80 && s.top==-96 && s.bottom==-32768);
    assert(s.overflowHidden==1 && s.width==20 && s.height==20);
    s=Style::resolve("text-[17px] text-zinc-900 bg-black/5 border border-[#caf] shadow-lg");
    assert(s.fontSize==17 && s.hasColor && s.color==0xff18181b);
    assert(s.hasBackground && s.background==0x0d000000);
    assert(s.hasBorderColor && s.borderColor==0xffccaaff && s.borderWidth==1 && s.shadow==10);
    s=Style::resolve("bg-[#12345678] text-center flex-row items-center justify-between flex-[2]");
    assert(s.background==0x78123456 && s.textAlign==Style::Center && s.row==1);
    assert(s.align==Style::Center && s.justify==Style::Between && s.flex==2);
    const char* cls="bg-accent hover:bg-blue-600 md:dark:hover:bg-red-500 px-3 py-1.5";
    for(unsigned state=0;state<32;state++) {
        for(int width=767;width<769;width++) {
            uint32_t expected=(state&Style::Hover)?
                (width>=768 && (state&Style::Dark)?0xffef4444:0xff2563eb):
                StyleTheme::defaults(state&Style::Dark).accent;
            s=Style::resolve(cls,state,width);
            Style c=Style::resolve(SaveButton,state,width);
            assert(s.background==expected && c.background==expected);
            assert(c.paddingLeft==12 && c.paddingTop==6 && c.paddingTop==s.paddingTop);
        }
    }
    StyleTheme custom=StyleTheme::defaults(false);
    custom.accent=0xff34abcd;
    assert(Style::resolve(cls,0,0,&custom).background==custom.accent);
    custom.accent=0xff998877;
    assert(Style::resolve(cls,0,0,&custom).background==custom.accent);
    assert(Style::resolve(SaveButton,0,0,&custom).background==custom.accent);
    assert(Style::resolve("focus:bg-white bg-black",Style::Focus).background==0xffffffff);
    assert(Style::resolve("disabled:opacity-50 active:opacity-80",Style::Disabled|Style::Active).opacity==50);
    assert(Style::resolve("sm:flex-row flex-col",0,639).row==0);
    assert(Style::resolve("sm:flex-row flex-col",0,640).row==1);
    s=Style::resolve("q:bg-white w-[42px]xx opacity-110 gap-9999999 text-[#xyz] p-0xx border-blue-999");
    assert(!s.hasBackground && !s.hasColor && !s.hasBorderColor && s.width==-1);
    assert(s.opacity==-1 && s.gap==-1 && s.paddingTop==-1);
    char large[1024];
    memset(large,'x',sizeof large);
    strcpy(large+1000," p-4");
    assert(Style::resolve(large).paddingLeft==16);
    s=Style::resolve("bg-gradient-to-r from-red-500 via-white to-transparent transition-colors");
    assert(s.hasGradient() && s.gradient==Style::Right && s.duration==150);
    assert(s.gradientColor(0,0,5,1)==0xffef4444);
    assert(s.gradientColor(2,0,5,1)==0xffffffff);
    assert(s.gradientColor(3,0,5,1)==0x80ffffff);
    assert(s.gradientColor(4,0,5,1)==0);
    s=Style::resolve("bg-linear-to-br from-accent dark:from-black to-white duration-200 transition",Style::Dark);
    assert(s.gradient==Style::DownRight && s.gradientColor(5,5,11,11)==0xff808080);
    assert(s.duration==200);
    assert(Style::resolve("grid grid-cols-2 lg:grid-cols-4",0,1024).columns==4);
    assert(Style::resolve("grid-cols-0 grid-cols-33").columns==-1);
    Style::clearCache();
    assert(!Style::resolve(nullptr).hasColor);
}
