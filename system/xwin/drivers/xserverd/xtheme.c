#include <ewoksys/vfs.h>
#include <tinyjson/tinyjson.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <stdio.h>
#include "xtheme.h"
#include "cursor.h"

/*the xwm theme follows the WM's own name, not the x server "theme" key:
  each WM project installs its pack under /usr/x/xwm/<its name>. Loading it
  here (boot / WM switch / registration) keeps the live state authoritative
  for the WM, which adopts it with GET_XWM_THEME instead of a disk reload.*/
void xserver_load_xwm_theme(x_t* x, const char* name) {
    if(name == NULL || name[0] == 0)
        return;
    if(x_load_xwm_theme(x, name, &x->config.xwm_theme) != 0)
        return;
    cursor_init(name, &x->cursor);
    memset(x->config.xwm_theme_name, 0, THEME_NAME_MAX);
    strncpy(x->config.xwm_theme_name, name, THEME_NAME_MAX-1);
    x_dirty(x, -1);
}

int x_load_theme(x_t* x, const char* name, x_theme_t* theme) {
    if(x == NULL || theme == NULL || name == NULL || name[0] == 0) 
        return -1;

    strncpy(theme->name, name, THEME_NAME_MAX-1);
    theme->hidpi = x->config.hidpi;
    theme->hidpi_scale = x->config.hidpi_scale;

    char fname[FS_FULL_NAME_MAX];
    snprintf(fname, FS_FULL_NAME_MAX-1, "%s/%s/x/theme.json", X_THEME_ROOT, name);
    json_var_t *conf_var = json_parse_file(fname);	

    theme->fontSize = json_get_int_def(conf_var, "font_size", DEFAULT_SYSTEM_FONT_SIZE);
    theme->fontSize = x_hidpi_size(theme->fontSize);

    const char* v = json_get_str_def(conf_var, "font", DEFAULT_SYSTEM_FONT);
    memset(theme->fontName, 0, FONT_NAME_MAX);
    strncpy(theme->fontName, v, FONT_NAME_MAX-1);

    theme->fgColor = json_get_int_def(conf_var, "fg_color", 0xffffffff);
    theme->bgColor = json_get_int_def(conf_var, "bg_color", 0xff000000);
    theme->docFGColor = json_get_int_def(conf_var, "doc_fg_color", 0xff000000);
    theme->docBGColor = json_get_int_def(conf_var, "doc_bg_color", 0xffffffff);

    theme->fgDisableColor = json_get_int_def(conf_var, "fg_disable_color", 0xff444444);
    theme->bgDisableColor = json_get_int_def(conf_var, "bg_disable_color", 0xff888888);

    theme->selectColor = json_get_int_def(conf_var, "select_color", 0);
    theme->selectBGColor = json_get_int_def(conf_var, "select_bg_color", 0);

    theme->titleColor = json_get_int_def(conf_var, "title_color", 0);
    theme->titleBGColor = json_get_int_def(conf_var, "title_bg_color", 0);
    theme->noWindowBG = json_get_int_def(conf_var, "no_window_bg", 0);

    if(conf_var != NULL)
        json_var_unref(conf_var);
    return 0;
}

int x_load_xwm_theme(x_t* x, const char* name, xwm_theme_t* theme) {
    if(theme == NULL || name == NULL || name[0] == 0) 
        return -1;

    char fname[FS_FULL_NAME_MAX];
    snprintf(fname, FS_FULL_NAME_MAX-1, "%s/%s/theme.json", X_XWM_THEME_ROOT, name);
    json_var_t* conf_var = json_parse_file(fname);

    theme->frameFGColor = json_get_int_def(conf_var, "frame_fg_color", 0xff222222);
    theme->frameBGColor = json_get_int_def(conf_var, "frame_bg_color", 0xffaaaaaa);
    theme->desktopFGColor = json_get_int_def(conf_var, "desktop_fg_color", 0xff555588);
    theme->desktopBGColor = json_get_int_def(conf_var, "desktop_bg_color", 0xff8888aa);
    theme->frameW = json_get_int_def(conf_var, "frame_width", 2);
    theme->shadow = json_get_int_def(conf_var, "shadow", 0);
    theme->round = json_get_int_def(conf_var, "round", 0);
    theme->titleH = json_get_int_def(conf_var, "title_h", 24);

    theme->titleH = x_hidpi_size(theme->titleH);
    theme->round = x_hidpi_size(theme->round);
    /*every metric in the xwm theme is hidpi-scaled here, so the server's
      compositing math and all WMs consume device pixels alike; theme files
      and setup store logical pixels*/
    theme->frameW = x_hidpi_size(theme->frameW);
    theme->shadow = x_hidpi_size(theme->shadow);
    /*the title text size is derived from the band height (2/3 of it), not
      a font_size config: it tracks the Title height setting and the HiDPI
      scale alike. XWM::updateTheme applies the same rule on the WM side.*/
    theme->fontSize = theme->titleH * 2 / 3;

    const char* v = json_get_str_def(conf_var, "font", DEFAULT_SYSTEM_FONT);
    memset(theme->fontName, 0, FONT_NAME_MAX);
    strncpy(theme->fontName, v, FONT_NAME_MAX-1);

    v = json_get_str_def(conf_var, "pattern", "");
    memset(theme->patternName, 0, THEME_NAME_MAX);
    strncpy(theme->patternName, v, THEME_NAME_MAX-1);

    theme->desktopPatternMode = json_get_int_def(conf_var, "pattern_mode", 0);

    theme->bgEffect = json_get_int_def(conf_var, "bg_effect", 0);
    theme->frameAlpha = json_get_int_def(conf_var, "frame_alpha",
            json_get_int_def(conf_var, "alpha", 0));
    theme->frameBlur = json_get_int_def(conf_var, "frame_blur", 0);
    theme->wsBlur = json_get_int_def(conf_var, "ws_blur", 0);

    /*a shadow is not a reason for frame alpha: it lives in its own strips
      right of and below the window, and the compositor handles those
      separately. frame alpha is only for frames that cut translucent pixels
      into the workspace (like rounded corners), and themes declare that
      themselves*/

    if(conf_var != NULL)
        json_var_unref(conf_var);
    return 0;
}
