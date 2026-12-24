#pragma once

/* P16 private wire format. Opaque ARGB colours, logical dimensions and
 * closed resource IDs only. No client-supplied paths or font names. */
typedef struct {
    unsigned id,dark,bg,surface,ink,muted,accent,on_accent,focus,border,
             terminal_bg,terminal_fg,cursor,selection,editor_bg,editor_fg,
             gap,radius,shadow,icons,wallpaper,font,preview;
} ew_theme_t;
enum { EW_DEFAULT, EW_ENDOR, EW_DARK, EW_CONTRAST, EW_THEME_COUNT };
#define EW_THEME_NAMES {"default","endor","dark","contrast"}
const ew_theme_t *theme_current(void);
void theme_init(int dark);
int theme_action(unsigned op,unsigned id);
unsigned theme_revision(void);
unsigned theme_saved_dark(void);
