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
enum { DESK_CONTROL=6, DESK_STATE=7 };
