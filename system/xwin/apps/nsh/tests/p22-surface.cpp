#include "../../../libs/widget++/include/Widget/NativeSurface.h"
#include <cassert>
#include <cstring>
#include <cstdio>
using namespace Ewok::NativeSurface;

int main() {
    const char *s=u8"Aé中🙂\nXY";
    auto edit=[&](Edit::Action a,int pos,int anchor=-1,bool extend=false) {
        return Edit::plan(s,int(strlen(s)),a,pos,anchor<0?pos:anchor,extend);
    };
    assert(edit(Edit::Left,5).cursor==3);
    assert(edit(Edit::Right,3).cursor==5);
    assert(edit(Edit::Right,4).cursor==5);
    assert(edit(Edit::Place,4).cursor==3);
    assert(edit(Edit::Left,0).cursor==0);
    assert(edit(Edit::Right,8).cursor==8);
    assert(edit(Edit::End,1).cursor==5);
    assert(edit(Edit::Home,8).cursor==6);
    auto all=edit(Edit::SelectAll,0);
    assert(all.cursor==8 && all.anchor==0);
    auto replace=edit(Edit::Insert,3,7);
    assert(replace.begin==3 && replace.end==7 && replace.cursor==3);
    auto erase=edit(Edit::Backspace,5);
    assert(erase.begin==3 && erase.end==5);
    auto remove=edit(Edit::Delete,3);
    assert(remove.begin==3 && remove.end==5);
    auto range=edit(Edit::Left,5,7,true);
    assert(range.cursor==3 && range.anchor==7);
    assert(edit(Edit::Right,3,7).cursor==7);
    Line lines[8];
    int count=0;
    auto collect=[&](Line line){lines[count++]=line;};
    auto width=[](const char*,int){return 1;};
    layout(s,strlen(s),3,width,collect);
    assert(count==3 && lines[0].end==3 && lines[1].end==5 && lines[2].begin==6);
    count=0;
    layout(" \n\n",3,1,width,collect);
    assert(count==3 && lines[0].width==1 && lines[1].width==0 && lines[2].begin==3);
    Viewport view{1,100};
    assert(view.scroll(INT32_MAX) && view.offset==100 && !view.scroll(1));
    assert(view.scroll(INT32_MIN) && view.offset==0);
    assert(view.coast(1000,16)==920 && view.offset==16);
    assert(view.coast(1000,101)==0 && view.offset==16);
    assert(view.coast(INT32_MAX,16)==0 && view.offset==100);
    assert(view.coast(INT32_MIN,16)==0 && view.offset==0);
    auto last=Band::visible(4096,100,900,INT32_MAX);
    assert(last.first==4081 && last.end==4096 && last.offset==408700);
    auto mid=Band::visible(4096,100,901,4001);
    assert(mid.first==34 && mid.end==56);
    assert(Band::visible(0,100,500,0).end==0);
    puts("PASS native UTF-8/UTF-16 editor, soft wrap, multiline, viewport and virtual rows");
}
