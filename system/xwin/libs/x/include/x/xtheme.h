#ifndef XTHEME_H
#define XTHEME_H

#include <ewoksys/ewokdef.h>
#include <font/font.h>

#ifdef __cplusplus
extern "C" {
#endif

#define X_THEME_ROOT        "/usr/x/themes"
/*xwm theme packs (theme.json + cursors) install with their WM project,
  flat under /usr/x/xwm/<name>; /usr/x/themes keeps the x server theme
  (x/theme.json) and per-app icon packs (xfinder, <app>/icon.png)*/
#define X_XWM_THEME_ROOT    "/usr/x/xwm"
#define THEME_NAME_MAX 64 
#define X_DEFAULT_XTHEME    "opencde"

typedef struct {
	uint32_t uuid;
	char     name[THEME_NAME_MAX];

	char     fontName[FONT_NAME_MAX];
	uint32_t fontSize;
	int32_t  charSpace;
	int32_t  lineSpace;

	uint32_t bgColor;
	uint32_t fgColor;

	uint32_t docBGColor;
	uint32_t docFGColor;

	uint32_t bgDisableColor;
	uint32_t fgDisableColor;

	uint32_t selectColor;
	uint32_t selectBGColor;

	uint32_t titleColor;
	uint32_t titleBGColor;

	bool noWindowBG;
	bool hidpi;
	float hidpi_scale;
} x_theme_t;

enum {
	DESKTOP_PATTERN_AUTO = 0,
	DESKTOP_PATTERN_TILE,
	DESKTOP_PATTERN_CENTER,
	DESKTOP_PATTERN_FIT
};

typedef struct {
	char     fontName[FONT_NAME_MAX];
	char     patternName[THEME_NAME_MAX];
	uint32_t titleH;
	uint32_t frameW;
	uint32_t shadow;
	uint32_t round; //radius of the rounded frame corners, 0 = square
	uint32_t fontSize;
	uint32_t frameBGColor;
	uint32_t frameFGColor;
	uint32_t desktopFGColor;
	uint32_t desktopBGColor;
	uint32_t desktopPatternMode;
	uint32_t bgEffect;
	bool     frameAlpha;
	/*xserverd keeps a clean per-window snapshot of whatever sits below the
	  window and hands it to xwm as the DRAW_FRAME desktop graph, so a frosted
	  frame can blur the real backdrop without ever sampling its own output*/
	uint32_t frameBlur;
	uint32_t wsBlur;
} xwm_theme_t;

#ifdef __cplusplus
}
#endif

#endif
