#pragma once

/* P16 private wire format. Opaque ARGB colours, logical dimensions and
 * closed resource IDs only. No client-supplied paths or font names. */
typedef struct {
    unsigned id,dark,bg,surface,ink,muted,accent,on_accent,focus,border,
             terminal_bg,terminal_fg,cursor,selection,editor_bg,editor_fg,
             gap,radius,shadow,icons,wallpaper,font,preview;
} ew_theme_t;
enum { EW_DEFAULT, EW_ENDOR, EW_DARK, EW_CONTRAST,
       EW_FOREST, EW_TOKYO, EW_MOCHA, EW_GRUVBOX, EW_NORD, EW_CUSTOM, EW_THEME_COUNT };
#define EW_THEME_NAMES {"default","endor","dark","contrast","forest","tokyo","mocha","gruvbox","nord","custom"}
const ew_theme_t *theme_current(void);
void theme_init(int dark);
int theme_action(unsigned op,unsigned id);
unsigned theme_revision(void);
unsigned theme_saved_dark(void);

/* The plugin layer has no file, path or user preference write capability. */
unsigned theme_plugin_color(const char *hex);
int theme_plugin_set(unsigned accent);

/* Style selectors are independent of colour previews. */
enum { EW_CUSTOM_WALLPAPER=1, EW_CUSTOM_ICONS, EW_CUSTOM_FONT, EW_CUSTOM_RESET };
int theme_reduced(void);
int theme_set_reduced(unsigned value);
int theme_customize(unsigned field,unsigned value);
