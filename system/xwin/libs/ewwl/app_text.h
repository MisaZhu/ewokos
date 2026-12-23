#pragma once
#include <font/wl_fonts.h>
#include <string.h>

/* One set per Wayland client. Chinese faces are opened only on demand. */
static font_t *body_face,*medium_face,*cn_face,*cn_title,*mono_face;
static int tried_cn,tried_title;

static int text_init(int terminal) {
    body_face=font_new("Roboto-Regular",true);
    medium_face=font_new("Roboto-Medium",false);
    if(terminal) {
        mono_face=font_new("Menlo",false);
        if(!mono_face) mono_face=font_new("Hack-Regular",true);
    }
    return body_face!=NULL;
}
static void text_finish(void) {
    if(mono_face) font_free(mono_face);
    if(cn_title) font_free(cn_title);
    if(cn_face) font_free(cn_face);
    if(medium_face) font_free(medium_face);
    if(body_face) font_free(body_face);
}
enum text_role { BODY_TEXT, TITLE_TEXT, TERM_TEXT };
static font_t *app_face(enum text_role role,uint32_t cp) {
    if(cp>=0x2e80) {
        if(!tried_title) { tried_title=1; cn_title=font_new("system-cn",false); }
        if(role!=TITLE_TEXT && !tried_cn) { tried_cn=1; cn_face=wl_body_cn(); }
        font_t *f=role==TITLE_TEXT ? cn_title:wl_cn_pick(cn_face,cn_title,cp);
        if(f) return f;
    }
    if(role==TITLE_TEXT && medium_face) return medium_face;
    if(role==TERM_TEXT && mono_face) return mono_face;
    return body_face;
}

/* Bound reads for truncated text from files, the terminal and browser. */
static inline uint32_t app_next(const char **text) {
    const unsigned char *s=(const unsigned char *)*text;
    unsigned c=*s++;
    *text=(const char *)s;
    if(c<128) return c;
    if(c<194 || c>244) return '?';
    int n=c<224 ? 1:c<240 ? 2:3;
    c&=63>>n;
    for(int i=0;i<n;i++) {
        if((*s&192)!=128) return '?';
        c=c*64+(*s++&63);
    }
    *text=(const char *)s;
    if((n==2 && c<2048) || (c>=0xd800 && c<=0xdfff) || n==3) return '?';
    return c;
}

/* graph_draw_unicode_font adds the face's own 26.6 ascender. Anchor
 * fallback glyphs to the primary baseline even in single-glyph editor calls.
 * A client keeps its faces for its entire lifetime. */
static inline int baseline_offset(enum text_role role,int size,font_t *face) {
    static struct offset { font_t *face; int dy; } cache[3][32];
    font_t *primary=app_face(role,0);
    if(face==primary || (unsigned)size>=32) return 0;
    struct offset *entry=&cache[role][size];
    if(entry->face!=face) {
        face_info_t base,other;
        entry->face=face;
        entry->dy=0;
        if(!font_get_face(primary,size,&base) && !font_get_face(face,size,&other))
            entry->dy=base.ascender/64-other.ascender/64;
    }
    return entry->dy;
}

static inline int app_glyph(graph_t *g,int x,int y,enum text_role role,int size,uint32_t color,uint32_t cp) {
    uint32_t w=0;
    font_t *face=app_face(role,cp);
    if(g) graph_draw_unicode_font(g,x,y+baseline_offset(role,size,face),cp,face,size,color,&w,NULL);
    else font_char_size(cp,face,size,&w,NULL);
    return (int)w;
}

static inline int app_line(graph_t *g,int x,int y,enum text_role role,int size,uint32_t color,const char *s) {
    int start=x;
    while(*s) x+=app_glyph(g,x,y,role,size,color,app_next(&s));
    return x-start;
}

static inline const char *app_tail(enum text_role role,int size,int width,const char *s) {
    const char *end=s+strlen(s);
    while(end>s) {
        const char *start=end-1;
        while(start>s && (*start&192)==128) start--;
        const char *p=start;
        width-=app_glyph(NULL,0,0,role,size,0,app_next(&p));
        if(width<0) break;
        end=start;
    }
    return end;
}
