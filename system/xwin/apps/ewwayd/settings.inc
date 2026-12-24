/* Settings is a private capability of a shell-launched Settings toplevel.
 * Never attach it to a fresh ewctl socket or a client-supplied app ID. */
#include "settings-api.h"

#include "settings-storage.inc"

static void pref_snapshot(pref_state_t *s) {
    desktop_state_t apps_state={0};
    shell_snapshot(&apps_state);
    const service_state_t *v=services_get();
    const ew_theme_t *t=theme_current();
    *s=(pref_state_t){.width=desktop_w,.height=desktop_h,.profile=profile,.clock=clock_only,
        .ime=ime,.keyboard=soft,.wallpaper=t->wallpaper,.icons=t->icons,.font=t->font,
        .workspace=wm_space+1,.spaces=wm_spaces,.layout=wm_modes[wm_space],
        .available=apps_state.available,.pinned=apps_state.pinned,.running=apps_state.running,
        .battery=v->battery,.charging=v->charging,.volume=v->volume,.brightness=v->brightness,
        .brightnessControl=v->brightness_control};
    snprintf(s->network,sizeof(s->network),"%s",v->network);
    for(int i=1;i<P17_ACTION_LIMIT;i++) strcpy(s->keys[i],bindings.map[i].text);
}

static int pref_apply(const pref_request_t *r) {
    unsigned v=r->value;
    if(r->action>=PREF_PLUGINS && r->action<PREF_SHORTCUT && v) return 0;
    switch(r->action) {
    case PREF_REDUCED: return theme_set_reduced(v);
    case PREF_PROFILE: return v<=2 && p17_mode(v);
    case PREF_CLOCK: return v<=1 && pref_input(v,ime);
    case PREF_IME: return v<=1 && pref_input(clock_only,v);
    case PREF_KEYBOARD:
        if(v>1) return 0;
        if(v!=(unsigned)soft) toggle_keys();
        return v==(unsigned)soft;
    case PREF_WALLPAPER: case PREF_ICONS: case PREF_FONT: case PREF_RESET:
        return theme_customize(r->action-PREF_WALLPAPER+1,v);
    case PREF_LAYOUT: return shell_space_action(DESK_LAYOUT,v,NULL);
    case PREF_SPACES: return shell_space_action(DESK_SPACES,v,NULL);
    case PREF_WORKSPACE: return shell_space_action(DESK_SWITCH,v,NULL);
    case PREF_PIN: return shell_action(DESK_PIN,v);
    case PREF_UNPIN: return shell_action(DESK_UNPIN,v);
    case PREF_LAUNCH: return v<EW_APP_desktop && shell_action(DESK_LAUNCH,v);
    case PREF_PLUGINS: return tools_open_panel(TOOL_PLUGINS);
    case PREF_SESSION: return tools_open_panel(TOOL_SESSION);
    case PREF_HELP: return p17_action(P17_HELP);
#ifndef EWWAYD_LEGACY
    case PREF_SLEEP: native_standby(1); return native_sleeping();
#endif
    case PREF_LOCK: return lock_available() && !lock_start();
    case PREF_RELOAD: return reload_keys();
    case PREF_SHORTCUT: return pref_shortcut(v,r->binding);
    default: return 0;
    }
}

int shell_preferences(peer_t *p,const word *a,unsigned n) {
    pref_request_t r;
    if(n!=sizeof(r)/4) return -1;
    memcpy(&r,a,sizeof(r));
    if(!r.nonce || !memchr(r.binding,0,sizeof(r.binding))) return -1;
    word response[2+sizeof(pref_state_t)/4]={r.nonce,0};
    unsigned count=2;
    connection_t *c=focus ? focus->conn:NULL;
    procinfo_t info;
    if(native_mode && p17_enabled() && !shell_blocked() && !overlay_module() && !p17_help_visible() &&
       !panel_open() && !menu && !space_menu && c && c->owner==p->conn && c->pixels &&
       c->settings_authorized && c->app==EW_APP_settings && c->start_id &&
       !identify_peer(c->owner,c->app_pid,c->app_uuid,&info) && matches(SETTINGS_APP,info.cmd)) {
        if(r.action==PREF_GET && !r.value) {
            pref_state_t s;
            pref_snapshot(&s);
            memcpy(response+2,&s,sizeof(s));
            count+=sizeof(s)/4;
            response[1]=1;
        } else {
            response[1]=!!pref_apply(&r);
            klog("P25_PREF action=%u value=%u ok=%u\n",r.action,r.value,response[1]);
        }
    }
    return queue(p,p->id[EW_TEXT],DESK_PREFS,response,count);
}
