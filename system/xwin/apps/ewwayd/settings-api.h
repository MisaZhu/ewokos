#pragma once
#include "shortcuts.h"

/* Private ew_text_v1 extension on the Settings window's own socket. No
 * handles, paths or arbitrary commands. Numeric fields are native words.
 * Reply is nonce, accepted, followed only on successful GET by the state. */
enum {
    PREF_GET, PREF_PROFILE, PREF_CLOCK, PREF_IME, PREF_KEYBOARD,
    PREF_WALLPAPER, PREF_ICONS, PREF_FONT, PREF_RESET,
    PREF_LAYOUT, PREF_SPACES, PREF_WORKSPACE, PREF_PIN, PREF_UNPIN, PREF_LAUNCH,
    PREF_PLUGINS, PREF_SESSION, PREF_HELP, PREF_SLEEP, PREF_LOCK, PREF_RELOAD, PREF_SHORTCUT, PREF_REDUCED
};
typedef struct {
    unsigned nonce,action,value;
    char binding[CHORD_MAX];
} pref_request_t;

typedef struct {
    unsigned width,height,profile,clock,ime,keyboard,wallpaper,icons,font;
    unsigned workspace,spaces,layout,available,pinned,running;
    int battery,charging,volume,brightness,brightnessControl;
    char network[32],keys[P17_ACTION_LIMIT][CHORD_MAX];
} pref_state_t;
_Static_assert(sizeof(pref_state_t)%4==0 && sizeof(pref_state_t)<=1008,"Settings reply size");

/* Settings only edits one action at a time. Reject reserved keys, aliases
 * of existing bindings and strings unsafe to insert into the JSON file. */
static inline int pref_rebind(keymap_t *draft,unsigned id,const char *text) {
    if(!id || id>=P17_ACTION_LIMIT || strlen(text)>=CHORD_MAX) return 0;
    unsigned key=chord(text);
    if(!key && strcmp(text,"None")) return 0;
    for(unsigned i=1;i<P17_ACTION_LIMIT;i++)
        if(i!=id && key && draft->map[i].key==key) return 0;
    draft->map[id].key=key;
    strcpy(draft->map[id].text,text);
    return 1;
}
