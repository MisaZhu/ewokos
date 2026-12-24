#pragma once
/* Stable P17 command IDs, shared by keyboard, pointer, touch and ewctl. */
enum {
    P17_PREV=1, P17_NEXT, P17_OVERVIEW, P17_SHOW_DESKTOP, P17_DOCK,
    P17_NOTICES, P17_CONTROL, P17_HELP, P17_LAUNCHER,
    P17_DESKTOP, P17_TABLET, P17_HYBRID, P17_TITLES,
    P17_TERMINAL, P17_EDITOR, P17_NEW_TERMINAL, P17_SHRINK, P17_GROW,
    P17_FLOAT, P17_CYCLE, P17_CLOSE, P17_RELOAD, P17_KEYBOARD,
    P17_SMART, P17_ACTION_LIMIT
};
int p17_action(int action);
int p17_mode(int mode);
void p17_dock_show(void);
void p17_titles_toggle(void);
int p17_help_visible(void);
int p17_enabled(void);
int p17_mode_current(void);
void p17_shortcuts_init(void);
