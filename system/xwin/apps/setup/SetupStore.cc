#include "SetupStore.h"
#include <x/x.h>
#include <tinyjson/tinyjson.h>
#include <ewoksys/vfs.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace Ewok {

/* the session user's home: xsession exports HOME (and USER); fall back to
   /home/$USER, then root, so a save never lands in a random cwd */
const char* setupUserHome(void) {
	static char home[FS_FULL_NAME_MAX];
	const char* h = getenv("HOME");
	if(h != NULL && h[0] != 0) {
		memset(home, 0, sizeof(home));
		strncpy(home, h, FS_FULL_NAME_MAX-1);
	}
	else {
		const char* user = getenv("USER");
		if(user == NULL || user[0] == 0)
			user = "root";
		snprintf(home, FS_FULL_NAME_MAX, "/home/%s", user);
	}
	return home;
}

/* mkdir is not recursive here; the home itself is ensured by sessiond */
static void ensureDir(const char* path) {
	if(access(path, F_OK) != 0)
		mkdir(path, 0755);
}

static bool writeConf(const char* sub, const char* fname, json_var_t* conf) {
	char dir[FS_FULL_NAME_MAX];
	snprintf(dir, FS_FULL_NAME_MAX, "%s/.setup", setupUserHome());
	ensureDir(dir);
	snprintf(dir, FS_FULL_NAME_MAX, "%s/.setup/%s", setupUserHome(), sub);
	ensureDir(dir);

	char path[FS_FULL_NAME_MAX];
	snprintf(path, FS_FULL_NAME_MAX, "%s/%s", dir, fname);

	char* s = json_var_to_cstr(conf);
	if(s == NULL)
		return false;
	int fd = open(path, O_WRONLY|O_CREAT|O_TRUNC, 0644);
	if(fd < 0) {
		free(s);
		return false;
	}
	int len = (int)strlen(s);
	bool ok = write(fd, s, len) == len;
	close(fd);
	free(s);
	return ok;
}

/* colors ride as "0x........" strings, the same form the system theme
   files use (tinyjson parses them back with strtoul base 16) */
static json_var_t* colorVar(uint32_t color) {
	char v[16];
	snprintf(v, sizeof(v), "0x%08x", color);
	return json_var_new_str(v);
}

/* runtime theme values are device pixels; theme files store logical
   pixels and the loader re-applies the hidpi scale on the way in */
static int logicalSize(uint32_t v) {
	float ratio = x_hidpi_ratio();
	if(ratio > 1.0f)
		return (int)(v / ratio + 0.5f);
	return (int)v;
}

bool setupSaveXTheme(const x_theme_t* theme) {
	if(theme == NULL)
		return false;
	json_var_t* conf = json_var_new_obj(NULL, NULL);
	/*the pack this file belongs to: XWM only overlays it onto the same name*/
	json_var_add(conf, "theme", json_var_new_str(theme->name));
	json_var_add(conf, "font", json_var_new_str(theme->fontName));
	json_var_add(conf, "font_size", json_var_new_int(logicalSize(theme->fontSize)));
	json_var_add(conf, "fg_color", colorVar(theme->fgColor));
	json_var_add(conf, "bg_color", colorVar(theme->bgColor));
	json_var_add(conf, "doc_fg_color", colorVar(theme->docFGColor));
	json_var_add(conf, "doc_bg_color", colorVar(theme->docBGColor));
	json_var_add(conf, "fg_disable_color", colorVar(theme->fgDisableColor));
	json_var_add(conf, "bg_disable_color", colorVar(theme->bgDisableColor));
	json_var_add(conf, "select_color", colorVar(theme->selectColor));
	json_var_add(conf, "select_bg_color", colorVar(theme->selectBGColor));
	json_var_add(conf, "title_color", colorVar(theme->titleColor));
	json_var_add(conf, "title_bg_color", colorVar(theme->titleBGColor));
	json_var_add(conf, "no_window_bg", json_var_new_int(theme->noWindowBG ? 1 : 0));
	bool ok = writeConf("x", "theme.json", conf);
	json_var_unref(conf);
	return ok;
}

bool setupSaveXwmTheme(const xwm_theme_t* theme, const char* wm) {
	if(theme == NULL)
		return false;
	json_var_t* conf = json_var_new_obj(NULL, NULL);
	/*the WM this theme belongs to: XWM skips it when another WM starts*/
	json_var_add(conf, "wm", json_var_new_str(wm != NULL ? wm : ""));
	json_var_add(conf, "font", json_var_new_str(theme->fontName));
	json_var_add(conf, "pattern", json_var_new_str(theme->patternName));
	json_var_add(conf, "pattern_mode", json_var_new_int(theme->desktopPatternMode));
	json_var_add(conf, "frame_fg_color", colorVar(theme->frameFGColor));
	json_var_add(conf, "frame_bg_color", colorVar(theme->frameBGColor));
	json_var_add(conf, "desktop_fg_color", colorVar(theme->desktopFGColor));
	json_var_add(conf, "desktop_bg_color", colorVar(theme->desktopBGColor));
	json_var_add(conf, "frame_width", json_var_new_int(logicalSize(theme->frameW)));
	json_var_add(conf, "shadow", json_var_new_int(logicalSize(theme->shadow)));
	json_var_add(conf, "round", json_var_new_int(logicalSize(theme->round)));
	json_var_add(conf, "title_h", json_var_new_int(logicalSize(theme->titleH)));
	json_var_add(conf, "bg_effect", json_var_new_int(theme->bgEffect));
	json_var_add(conf, "frame_alpha", json_var_new_int(theme->frameAlpha ? 1 : 0));
	json_var_add(conf, "frame_blur", json_var_new_int(theme->frameBlur));
	json_var_add(conf, "ws_blur", json_var_new_int(theme->wsBlur));
	bool ok = writeConf("xwm", "theme.json", conf);
	json_var_unref(conf);
	return ok;
}

bool setupSaveXtermConf(const xterm_conf_t* conf) {
	if(conf == NULL)
		return false;
	json_var_t* j = json_var_new_obj(NULL, NULL);
	json_var_add(j, "font", json_var_new_str(conf->font));
	json_var_add(j, "font_size", json_var_new_int(conf->fontSize));
	json_var_add(j, "fg_color", colorVar(conf->fgColor));
	json_var_add(j, "bg_color", colorVar((conf->bgColor & 0x00ffffffu) |
			((uint32_t)conf->transparent << 24)));
	json_var_add(j, "transparent", json_var_new_int(conf->transparent));
	json_var_add(j, "char_space", json_var_new_int(conf->charSpace));
	json_var_add(j, "line_space", json_var_new_int(conf->lineSpace));
	json_var_add(j, "max_rows", json_var_new_int(conf->maxRows));
	bool ok = writeConf("xterm", "config.json", j);
	json_var_unref(j);
	return ok;
}

bool setupSaveXlauncherConf(const xlauncher_conf_t* conf) {
	if(conf == NULL)
		return false;
	json_var_t* j = json_var_new_obj(NULL, NULL);
	json_var_add(j, "item_size", json_var_new_int((int)conf->itemSize));
	json_var_add(j, "icon_size", json_var_new_int((int)conf->iconSize));
	bool ok = writeConf("xlauncher", "config.json", j);
	json_var_unref(j);
	return ok;
}

}