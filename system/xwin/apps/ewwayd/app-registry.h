#pragma once

/*
 * Row numbers are one-based wire IDs. Keep this table append-only: the
 * first sixteen bits of EW2 preferences store the corresponding pin flags.
 * Only shell.c expands the executable and resource columns. In particular
 * neither the TSX bridge nor ewctl receives an arbitrary command line.
 *
 * key, native title, compact title, Chinese, badge, color, icon,
 * executable, resource, default dock offset, supports explicit new window,
 * P11 initial dp width and height (zero for non-P11 entries)
 */
#define EW_APPS(X) \
 X(notes, "Notes", "Notes", "便笺", "N", "#ad6a1a", "xread", NULL, NULL, -35, 0, 560, 400) \
 X(calc, "Calculator", "Calculator", "计算器", "=", "#395ea0", "calculator", NULL, NULL, 35, 0, 320, 428) \
 X(counter, "NSH", "Counter", "计数器", "+1", "#16806a", "nsh", NSH, "/apps/nsh/res/App.tsx", -105, 0, 0, 0) \
 X(palette, "Palette", "Palette", "调色板", "P", "#bc4a63", "xtheme", PALETTE, NULL, 105, 0, 360, 260) \
 X(gallery, "NSH Gallery", "Gallery", "组件库", "G", "#7657b3", "ximg", NSH " --gallery", "/apps/nsh/res/gallery/App.tsx", 0, 0, 0, 0) \
 X(gomoku, "Gomoku", "Gomoku", "五子棋", "5", "#865635", "xeyes", NSH " --gomoku", "/apps/gomoku/res/App.tsx", 0, 0, 0, 0) \
 X(activity, "Activity Monitor", "Activity", "活动监视器", "A", "#137a80", "xprocs", NSH " --activity", "/apps/activity/res/App.tsx", 0, 0, 0, 0) \
 X(files, "Files", "Files", "文件", "F", "#2972c9", "xfinder", DAILY " files", NULL, 0, 0, 720, 540) \
 X(terminal, "Terminal", "Terminal", "终端", ">_", "#223751", "xterm", DAILY " terminal", NULL, 0, 1, 720, 540) \
 X(settings, "Settings", "Settings", "设置", "S", "#57697f", "xtheme", DAILY " settings", NULL, 0, 0, 720, 540) \
 X(images, "Images", "Images", "图片", "I", "#268365", "ximg", DAILY " images", NULL, 0, 0, 720, 540) \
 X(editor, "Editor", "Editor", "编辑器", "E", "#8451a9", "xread", DAILY " editor", NULL, 0, 0, 720, 540) \
 X(calendar, "Calendar", "Calendar", "日历", "31", "#c14853", "calendar", DAILY " calendar", NULL, 0, 0, 720, 540) \
 X(network, "Network", "Network", "网络", "@", "#197a9f", "xwifi", ONLINE " network", NULL, 0, 0, 720, 540) \
 X(browser, "Browser", "Browser", "浏览器", "B", "#235fbe", "xapps", ONLINE " browser", NULL, 0, 0, 720, 540) \
 X(media, "Media", "Media", "媒体", "M", "#a43f77", "SndPlayer", ONLINE " media", NULL, 0, 0, 720, 540) \
 X(desktop, "Desktop", "Desktop", "桌面", "D", "#225da9", "nsh", NULL, NULL, 0, 0, 900, 600)

#define EW_APP_ID(key) "org.ewokos." #key
#define EW_APP_ENUM(key,...) EW_APP_##key,
enum {
    EW_APP_NONE=0,
    EW_APPS(EW_APP_ENUM)
    EW_APP_COUNT=EW_APP_desktop
};
#undef EW_APP_ENUM
