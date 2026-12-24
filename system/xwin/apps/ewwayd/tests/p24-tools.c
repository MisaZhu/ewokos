#include <stdio.h>
#include <assert.h>
enum { TOOL_MENU=1,TOOL_CLIPS,TOOL_CALC,TOOL_PLUGINS,TOOL_SESSION };
#include "../tool-grid.h"
int main(void) {
    const int sizes[][2]={{320,360},{640,360},{600,450},{960,540},{1280,720},{800,1280},{2560,1600}};
    for(unsigned i=0;i<sizeof(sizes)/sizeof(sizes[0]);i++) {
        int w=sizes[i][0],h=sizes[i][1];
        for(int p=TOOL_MENU;p<=TOOL_SESSION;p++) {
            tool_grid_t m=tool_grid(w,h,p);
            tool_rect_t r=m.panel,c=tool_rect(m,GRID_CLOSE);
            assert(r.x>=0 && r.y>=0 && r.x+r.w<=w && r.y+r.h<=h);
            assert(tool_hit(m,c.x,c.y)==GRID_CLOSE);
            assert(tool_hit(m,c.x+c.w-1,c.y+c.h-1)==GRID_CLOSE);
            assert(tool_hit(m,r.x+r.w,r.y)==GRID_OUT && tool_hit(m,r.x,r.y+r.h)==GRID_OUT);
            assert(tool_hit(m,r.x+12,r.y)==GRID_BLANK);
            unsigned mask=(1u<<m.count)-1;
            for(int j=0;j<m.count;j++) {
                tool_rect_t a=tool_rect(m,j);
                assert(a.w>=44 && a.h>=44 && a.y>=c.y+c.h);
                assert(tool_hit(m,a.x,a.y)==j);
                assert(tool_hit(m,a.x+a.w-1,a.y+a.h-1)==j);
                assert(tool_hit(m,a.x+a.w,a.y+a.h-1)!=j);
                assert(tool_hit(m,a.x,a.y+a.h)!=j);
                assert(tool_step(m,j,1,mask)==(j+1)%m.count);
                assert(tool_step(m,j,-1,mask)==(j+m.count-1)%m.count);
                assert(tool_step(m,j,1,0)==GRID_BLANK);
            }
        }
    }
    tool_grid_t calc=tool_grid(1280,720,TOOL_CALC);
    assert(tool_step(calc,15,4,0x7ffff)==18);
    assert(tool_step(calc,3,-4,0x7ffff)==18);
    assert(tool_step(calc,18,4,0x7ffff)==2);
    assert(tool_hit(calc,750,514)==18 && tool_hit(calc,900,514)==18);
    tool_grid_t hist=tool_grid(1280,720,TOOL_CLIPS);
    assert(tool_step(hist,0,1,0x31)==4);
    assert(tool_step(hist,4,-1,0x31)==0);
    puts("PASS native tool geometry, touch target size, key wrap and sparse clipboard");
}
