#include <Widget/Selector.h>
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
    s=Style::resolve("animate-bounce animate-none");
    assert(s.animation==Style::None);
    assert(Style::resolve("animate-spin").sample(250,16,16).rotate==90);
    assert(Style::resolve("animate-ping").sample(750,16,16).opacity==0);
    assert(Style::resolve("animate-pulse").sample(1000,16,16).opacity==50);
    assert(Style::resolve("animate-bounce").sample(0,16,16).translateY==-4);
    s=Style::resolve("group-active:scale-[0.97] dark:odd:peer-checked:bg-white",
        Style::GroupActive|Style::Dark|Style::Odd|Style::PeerChecked);
    assert(s.scale==97 && s.background==0xffffffff);
    assert(Style::mix(0xff000000,0xffffffff,50,100)==0xff808080);
    s=Style::resolve("bg-linear-45 from-rose-400 via-fuchsia-500 to-indigo-500");
    assert(s.hasGradient() && s.via==0xffd946ef);
    s=Style::resolve("bg-radial from-yellow-200 to-orange-500 to-70%");
    assert(s.hasGradient() && s.gradientColor(4,4,9,9)==s.from && s.gradientColor(4,0,9,9)==s.to);
    s=Style::resolve("bg-conic from-red-500 via-green-500 to-red-500");
    assert(s.hasGradient() && s.gradientColor(4,0,9,9)==s.from && s.gradientColor(4,8,9,9)==s.via);
    assert(s.gradientColor(8,4,9,9)==s.gradientColor(0,4,9,9));
    s=Style::resolve("shadow-[0_1px_1px_rgba(0,0,0,0.5)]");
    assert(s.shadowY==1 && s.shadow==1 && s.shadowColor==0x80000000);
    s=Style::resolve("inset-shadow-sm inset-shadow-black/10");
    assert(s.insetShadow && s.shadow==2 && s.shadowColor==0x1a000000);
    StyleElement root{"Root","app","",0,1,1,nullptr,nullptr,nullptr,nullptr};
    StyleElement row{"View","","row",0,1,1,&root,nullptr,nullptr,nullptr};
    StyleElement first{"Icon","ico","item",0,1,2,&row,nullptr,nullptr,nullptr};
    StyleElement second{"Text","name","item title",Style::Hover,2,2,&row,&first,nullptr,nullptr};
    assert(StyleSheet::matches("#app > .row Text.item:hover",second));
    assert(StyleSheet::matches("View > Icon + Text:nth-child(2n):not(:disabled)",second));
    assert(StyleSheet::matches(".item ~ [class~=title]:nth-last-child(1)",second));
    assert(StyleSheet::matches("Label, :is(Text, Button):where(.item):last-child",second));
    assert(!StyleSheet::matches("View > Text:first-child",second));
    assert(!StyleSheet::matches("#app > Text",second));
    assert(!StyleSheet::matches("Text:not(.title)",second));
    StyleRule rules[]={{"#name","bg-white"},{".item","bg-black"},{"#app .row","p-4"}};
    StyleSheet sheet{rules,3};
    assert(sheet.resolve(second).background==0xffffffff);
    assert(!StyleSheet::matches("Text:not(:unknown)",second));
    assert(!StyleSheet::matches("Text:not(:nth-child(bad))",second));
    assert(!StyleSheet::matches("Text > > Button",second));
    StyleRule high[]={{":not(#other)","bg-black"},{".item.title","bg-white"}};
    StyleSheet cascade{high,2};
    assert(cascade.resolve(second).background==0xff000000);
    high[0].selector=":is(.item,#other)";
    assert(cascade.resolve(second).background==0xff000000);
    high[0].selector=":where(#name)";
    assert(cascade.resolve(second).background==0xffffffff);
    char small[8];
    assert(!sheet.collect(second,small,sizeof small));
}
