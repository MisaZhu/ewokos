#pragma once
#include "services.h"
/* Private, version-matched shell link. All geometry in logical dp.
 * Only a host-confirmed hit on a validated region can dispatch an action. */
enum {
    RS_BAR=1, RS_DOCK=2, RS_SPACES=4, RS_LAUNCHER=8, RS_OVERVIEW=16,
    RS_CONTROL=32, RS_NOTICES=64, RS_OSD=128, RS_ALL=255
};
enum {
    RA_NONE=0, RA_LAUNCH, RA_NEW, RA_PIN, RA_UNPIN, RA_SPACE, RA_MOVE,
    RA_LAYOUT, RA_STEP, RA_FLOAT, RA_MAX, RA_MIN, RA_CLOSE, RA_LEFT, RA_RIGHT,
    RA_PICK, RA_OPEN, RA_DISMISS, RA_THEME, RA_SLEEP, RA_LOCK, RA_CLEAR,
    RA_VOLUME, RA_BRIGHTNESS, RA_KEYBOARD, RA_IME, RA_PAGE, RA_SEARCH,
    RA_DIRECTION, RA_SWAP, RA_COUNT, RA_CYCLE, RA_RETRY, RA_CANCEL, RA_FONT,
    RA_PLUGIN, RA_PROFILE, RA_TOOL, RA_PRESET, RA_ANSWER, RA_FILE, RA_LAST
};
/* op/arg are numeric. Application ids and space numbers start at 1.
 * RA_OPEN arg = RS_* module, RA_PICK arg = window.id. */
enum { RD_RECT=1, RD_TEXT, RD_HIT, RD_ICON, RD_PREVIEW };
enum { RS_WINDOWS=32, RS_COMMANDS=384, RS_FILES=24, RS_MAGIC=0x45573234 };
typedef struct {
    int id, app, space, minimized, focused;
    char title[64];
} resident_window_t;
typedef struct {
    unsigned epoch, modules;
    int width,height,bar,dock,overlay,page,selected,keyboard,ime,language;
    int lock_available,dock_page,osd_app,osd_cancel,search_keys;
    char query[96],osd[128];
    int profile,documents;
    char answer[32];
    struct { int id,recent; char name[96]; } files[RS_FILES];
    /* Sanitized data only. Plugins never receive the shell snapshot. */
    char plugin_label[16],plugin_alias[24];
    int plugin_clock,plugin_battery,plugin_app;
    desktop_state_t desktop;
    ew_theme_t theme;
    space_prefs_t spaces;
    service_state_t services;
    int count;
    resident_window_t windows[RS_WINDOWS];
} resident_state_t;
typedef struct {
    int module,kind,x,y,w,h;
    unsigned color;
    int size,op,arg; /* size = radius/font dp. arg = icon app or preview window id. */
    char text[96];
} resident_draw_t;
typedef struct {
    unsigned epoch,modules,count;
    resident_draw_t items[RS_COMMANDS];
} resident_frame_t;
/* One outstanding snapshot. The borrower retains exclusive access until
 * ipc_return_memory; no other process holds a shared mapping. */
typedef struct {
    resident_state_t state;
    resident_frame_t frame;
} resident_page_t;
