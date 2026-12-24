#pragma once
#include "app-registry.h"

/* Stable one-based IDs; zero is absent. Bit i and windows[i] refer to
 * application i+1. All fields are native-endian Wayland uints. */
enum { DESK_APPS=EW_APP_COUNT, DESK_RECENTS=3 };
typedef struct {
    unsigned revision, available, pinned, running, starting, focused, workspace;
    unsigned recent[DESK_RECENTS], windows[DESK_APPS], dark, dpi, dock[DESK_APPS];
} desktop_state_t;

/* name, stable opcode, CLI verb */
#define DESK_ACTIONS(X) \
    X(LAUNCH,     1, "launch") \
    X(FOCUS,      2, "focus") \
    X(NEW_WINDOW, 3, "new-window") \
    X(PIN,        4, "pin") \
    X(UNPIN,      5, "unpin")
#define DESK_ENUM(name, code, verb) DESK_##name=code,
enum {
    DESK_ACTIONS(DESK_ENUM)
    DESK_LIST=6, DESK_WATCH=7
};
#undef DESK_ENUM
/* ew_text_v1 request 6: nonce, operation, application ID (0 for reads).
 * Event 6: nonce, operation, accepted. Event 7: nonce, full snapshot.
 * Revision 0 denotes redaction during lock/standby. */
enum { DESK_CONTROL=6, DESK_STATE=7, DESK_DOCUMENT=8, DESK_PREFS=9 };

/* P14 uses a separate query to keep the size and wire format of P13's
 * list/watch messages unchanged. Workspace numbers on the wire start at 1.
 * Names are zero-padded UTF-8. No paths or executable text are accepted. */
enum { SPACE_COUNT=10, SPACE_NAME=24 };
typedef struct {
    unsigned count, mode[SPACE_COUNT], ratio[SPACE_COUNT], home[DESK_APPS];
    char names[SPACE_COUNT][SPACE_NAME];
} space_prefs_t;
enum { DESK_SPACES_INFO=8, DESK_LAYOUT, DESK_SPACES, DESK_SWITCH, DESK_MOVE,
       DESK_DIRECTION, DESK_SWAP, DESK_STEP, DESK_FLOAT, DESK_ASSIGN, DESK_RENAME };
/* P15 only exposes module ownership. No process IDs, titles or private
 * command data are returned by the public desktop query. */
enum { DESK_MODULES=19, DESK_MODULE=20 };
typedef struct { unsigned requested,active; } module_info_t;

/* DESK_THEME_WATCH on an existing ew_text_v1 connection opts in to
 * DESK_STATE events (nonce followed by the complete ew_theme_t). */
#include "theme.h"
/* An opt-in WATCH tag keeps the P16 wire size and all legacy replies.
 * Shadow intensity occupies bits 0..7. ewwl removes bit 8 before delivery. */
#define EW_MOTION_WATCH 0x54484d32u
#define EW_MOTION_FLAG 0x100u
enum { DESK_THEME_INFO=21, DESK_THEME_PREVIEW, DESK_THEME_APPLY,
       DESK_THEME_CANCEL, DESK_THEME_RELOAD, DESK_THEME_WATCH };

/* P17 uses separate snapshots to keep DESK_LIST backward compatible. */
enum { DESK_ACTION=27, DESK_KEYS };
