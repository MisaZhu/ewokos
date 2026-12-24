#include "UI.h"
#include <graph/graph_svg.h>
#include <stdio.h>

namespace {
// Original System Settings artwork on a shared 24-unit grid.
struct Glyph { const char *key, *tile, *line, *fill, *weight; };
const Glyph glyphs[]={
    {"account","#859bb4","","M15.5 8A3.5 3.5 0 1 1 8.5 8A3.5 3.5 0 1 1 15.5 8 M5 20Q5 13 12 13Q19 13 19 20Z","1.6"},
    {"family","#6c7ada","M3 18Q5 11 9 15 M21 18Q19 11 15 15","M15.5 8A3.5 3.5 0 1 1 8.5 8A3.5 3.5 0 1 1 15.5 8 M5 20Q5 13 12 13Q19 13 19 20Z","1.6"},
    {"wifi","#078af9","M4 9Q12 2 20 9 M7 12.6Q12 8.2 17 12.6 M10 16Q12 14 14 16","M10 16H14L12 18Z","2.2"},
    {"bluetooth","#078af9","M7 7L16 16L11 20V4L16 8L7 17","","1.6"},
    {"network","#078af9","M20 12A8 8 0 1 1 4 12A8 8 0 1 1 20 12Z M4 12H20 M12 4C5 9 8 18 12 20C16 18 19 9 12 4 M6 7Q12 11 18 7 M6 17Q12 13 18 17","","1.2"},
    {"vpn","#078af9","M12 4L19 7V12Q19 17 12 20Q5 17 5 12V7Z M9 12L11 14L15 10","","1.6"},
    {"battery","#34c759","","M6 8H17Q19 8 19 10V14Q19 16 17 16H6Q4 16 4 14V10Q4 8 6 8 M20 10H21V14H20Z","1.6"},
    {"general","#92949b","M19 12A7 7 0 1 1 5 12A7 7 0 1 1 19 12Z M15 12A3 3 0 1 1 9 12A3 3 0 1 1 15 12ZM19.0 12.0L22.0 12.0M18.3 15.0L21.0 16.3M16.4 17.5L18.2 19.8M13.6 18.8L14.2 21.7M10.4 18.8L9.8 21.7M7.6 17.5L5.8 19.8M5.7 15.0L3.0 16.3M5.0 12.0L2.0 12.0M5.7 9.0L3.0 7.7M7.6 6.5L5.8 4.2M10.4 5.2L9.8 2.3M13.6 5.2L14.2 2.3M16.4 6.5L18.2 4.2M18.3 9.0L21.0 7.7","","1.6"},
    {"access","#078af9","M21 12A9 9 0 1 1 3 12A9 9 0 1 1 21 12Z M6 9Q12 11 18 9 M9 18L12 10L15 18","M10.5 6H13.5V8.5H10.5Z","1.6"},
    {"appearance","#17171a","M20 12A8 8 0 1 1 4 12A8 8 0 1 1 20 12Z","M12 4A8 8 0 0 0 12 20Z","1.6"},
    {"dock","#18181c","M4 6H20V18H4Z M4 9H20 M8 15H16","","1.6"},
    {"display","#078af9","M12 3V6 M12 18V21 M3 12H6 M18 12H21 M5 5L7 7 M17 17L19 19 M5 19L7 17 M17 7L19 5","M16 12A4 4 0 1 1 8 12A4 4 0 1 1 16 12","1.6"},
    {"menu","#92949b","M7 5H17A2.5 2.5 0 0 1 17 10H7A2.5 2.5 0 0 1 7 5 M7 14H17A2.5 2.5 0 0 1 17 19H7A2.5 2.5 0 0 1 7 14","M6 6H10V9H6Z M14 15H18V18H14Z","1.6"},
    {"siri","#7155cc","M3 12Q6 1 12 12T21 12 M3 12Q6 23 12 12T21 12 M3 12H21","","1.6"},
    {"spotlight","#92949b","M16 16L21 21 M17 10.5A6.5 6.5 0 1 1 4 10.5A6.5 6.5 0 1 1 17 10.5Z","","1.6"},
    {"wallpaper","#08bdde","M12 12C-1 -4 25 -4 12 12C-1 28 25 28 12 12C-4 -1 -4 25 12 12C28 -1 28 25 12 12Z","","1.6"},
    {"notifications","#ff404b","","M5 17L7 14V10A5 5 0 0 1 17 10V14L19 17Z M10 18H14Q12 22 10 18","1.6"},
    {"sound","#fb315c","M14 9Q17 12 14 15 M17 6Q23 12 17 18","M4 10H7L12 5V19L7 14H4Z","1.6"},
    {"focus","#6558fa","","M11 4A8 8 0 1 0 20 14Q9 16 11 4","1.6"},
    {"screen","#6558fa","M7 5H17L16 9L8 15L7 19H17L16 15L8 9Z","","1.6"},
    {"screenlock","#151517","M8 11V8A4 4 0 0 1 16 8V11","M6 10H18V19H6Z","1.6"},
    {"privacy","#078af9","M8 14V6 M11 14V4 M14 14V5 M17 14V7","M5 11L9 14V12H18Q18 21 12 20Q8 20 5 11","1.6"},
    {"touch","#f95772","M5 12C5 1 19 1 19 12 M7 16C9 13 6 8 12 8S14 15 18 17 M10 19C12 16 10 11 12 11S12 16 15 20","","1.6"},
    {"users","#078af9","M3 18Q5 11 9 15 M21 18Q19 11 15 15","M15.5 8A3.5 3.5 0 1 1 8.5 8A3.5 3.5 0 1 1 15.5 8 M5 20Q5 13 12 13Q19 13 19 20Z","1.6"},
    {"lock","","M7 12V8A5 5 0 0 1 17 8V12","M5 10H19V21H5Z","2"},
    {"signal","","M4 9Q12 2 20 9 M7 12.6Q12 8.2 17 12.6 M10 16Q12 14 14 16","M10 16H14L12 18Z","2.4"},
    {"next","","M8 4L16 12L8 20","","2"},
    {"back","","M16 4L8 12L16 20","","2"},
    {"check","","M4 12L10 18L20 5","","2.5"},
    {"search","","M16 16L21 21 M17 10.5A6.5 6.5 0 1 1 4 10.5A6.5 6.5 0 1 1 17 10.5Z","","2"},
    {"more","","M22 12A10 10 0 1 1 2 12A10 10 0 1 1 22 12Z","M6 11H9V14H6Z M11 11H14V14H11Z M16 11H19V14H16Z","1.6"},
};

struct Cache {
    graph_t* image=nullptr;
    const char* pen=nullptr;
    ~Cache(){if(image) graph_free(image);}
};
}

void UI::icon(const char* key,int x,int cy,int size,const char* color) {
    grect_t r=rect(x,cy-size/2,size,size);
    r.y=top+px(cy)-r.h/2;
    grect_t visible=r;
    if(!grect_insect(&g->clip,&visible)) return;
    // Keep the sidebar and detail-size variants independently.
    static Cache cache[sizeof glyphs/sizeof *glyphs][2];
    for(unsigned i=0;i<sizeof glyphs/sizeof *glyphs;i++) {
        const auto& glyph=glyphs[i];
        if(strcmp(key,glyph.key)) continue;
        auto& item=cache[i][size==21];
        const char* pen=color?color:*glyph.tile?"#ffffff":"#26262a";
        if(!item.image || item.image->w!=r.w || strcmp(pen,item.pen)) {
            char svg[1536];
            int n=snprintf(svg,sizeof svg,
                "<svg xmlns='http://www.w3.org/2000/svg' width='%d' height='%d' viewBox='0 0 24 24'>"
                "<rect width='24' height='24' rx='%d' fill='%s'/>"
                "<path fill='none' stroke='%s' stroke-linecap='round' stroke-linejoin='round' stroke-width='%s' d='%s'/>"
                "<path fill='%s' d='%s'/></svg>",
                r.w,r.h,!strcmp(key,"account")?12:6,*glyph.tile?glyph.tile:"none",pen,glyph.weight,glyph.line,pen,glyph.fill);
            if(n<0 || n>=(int)sizeof svg) return;
            if(item.image) graph_free(item.image);
            item.image=svg_image_new_from_data((const uint8_t*)svg,n);
            item.pen=pen;
        }
        if(item.image) graph_blt_alpha(item.image,0,0,r.w,r.h,g,r.x,r.y,r.w,r.h,255);
        return;
    }
}
