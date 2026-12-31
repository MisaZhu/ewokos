#ifndef SETUP_STORE_H
#define SETUP_STORE_H

#include <x/xtheme.h>

namespace Ewok {

/* Persist the appearance settings under /home/$USER/.setup so they survive
   a reboot: x/theme.json holds the system (x) theme, xwm/theme.json the
   window-manager theme, both in the same schema as the system theme files
   (x theme under /usr/x/themes/<name>/x/, WM theme under /usr/x/xwm/<name>/).
   At session start xwm reads them first and overlays
   them onto the system theme (see XWM::loadTheme), for the x server theme
   and the WM theme alike. Sizes are stored in logical (pre-hidpi) pixels,
   exactly like the system theme files.
   xterm/config.json holds the terminal settings in the same schema as
   apps/xterm/res/config.json; xterm overlays it onto its own defaults.
   xlauncher/config.json holds the launcher form (dock or bottom toolbar)
   and the item/icon sizes in the same schema as
   /usr/x/xlauncher/xlauncher.json; xlauncher overlays them live.
   The x/xwm theme files also record the pack/WM name they were saved under
   ("theme" / "wm"): XWM only overlays them back onto that same pack/WM, so
   a saved tweak from one WM never overrides the next WM's own theme. */
bool setupSaveXTheme(const x_theme_t* theme);
bool setupSaveXwmTheme(const xwm_theme_t* theme, const char* wm);

/* terminal settings, logical (pre-hidpi) font size like the xterm res config */
typedef struct {
	char font[FONT_NAME_MAX];
	uint32_t fontSize;
	uint32_t fgColor;
	uint32_t bgColor;      /* rgb only; the alpha rides in transparent */
	uint8_t  transparent;
	int32_t  charSpace;
	int32_t  lineSpace;
	uint32_t maxRows;
} xterm_conf_t;
bool setupSaveXtermConf(const xterm_conf_t* conf);

/* launcher form: floating dock or full-width bottom toolbar */
typedef enum {
	XLAUNCHER_MODE_DOCK = 0,
	XLAUNCHER_MODE_TOOLBAR = 1
} xlauncher_mode_t;

/* launcher/dock settings, logical (pre-hidpi) pixels like xlauncher.json */
typedef struct {
	uint32_t mode;      /* xlauncher_mode_t */
	uint32_t itemSize;
	uint32_t iconSize;
} xlauncher_conf_t;
bool setupSaveXlauncherConf(const xlauncher_conf_t* conf);

/* the session user's home dir (HOME, then /home/$USER, then /home/root) */
const char* setupUserHome(void);

}

#endif