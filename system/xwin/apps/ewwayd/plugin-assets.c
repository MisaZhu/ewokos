#include "plugin-assets.h"
#include "plugins.h"
#include "app-registry.h"
#include "theme.h"
#include <string.h>
#ifndef EW_PREFS_HOST_TEST
#include <ewoksys/klog.h>
#endif

static struct {
    int app;
    char alias[24];
    unsigned accent;
} installed;

static int same_name(const char *a,const char *b) {
    while(*a && *b) {
        int x=*a++,y=*b++;
        if(x>='A' && x<='Z') x+='a'-'A';
        if(y>='A' && y<='Z') y+='a'-'A';
        if(x!=y) return 0;
    }
    return !*a && !*b;
}

static int target(const plugin_t *p) {
    static const struct { const char *key,*title,*compact; } apps[]={
#define ENTRY(key,title,compact,...) [EW_APP_##key]={#key,title,compact},
        EW_APPS(ENTRY)
#undef ENTRY
    };
    if(!memchr(p->app,0,sizeof(p->app)) || !memchr(p->alias,0,sizeof(p->alias))) return 0;
    const char *s=p->alias;
    if(!*s || *s==' ') return 0;
    for(;*s;s++) {
        if((*s>='a' && *s<='z') || (*s>='A' && *s<='Z') ||
           (*s>='0' && *s<='9') || *s=='-' || (*s==' ' && s[1] && s[1]!=' ')) continue;
        return 0;
    }
    int id=0;
    for(int i=1;i<=EW_APP_COUNT;i++) {
        if(same_name(p->alias,apps[i].key) || same_name(p->alias,apps[i].title) ||
           same_name(p->alias,apps[i].compact)) return 0;
        if(i!=EW_APP_desktop && !strcmp(p->app,apps[i].key)) id=i;
    }
    return id;
}

int plugins_assets_validate(const plugin_t *p) {
    if(!p) return 0;
    if(p->permissions&PL_APP) {
        if(!target(p)) return 0;
    } else if(*p->alias || *p->app) return 0;
    if(p->permissions&PL_THEME)
        return p->accent[7]==0 && theme_plugin_color(p->accent)!=0;
    return !*p->accent;
}

void plugins_assets_set(const plugin_t *p) {
    memset(&installed,0,sizeof(installed));
    if(p && p->enabled && !p->fault && plugins_assets_validate(p)) {
        if(p->permissions&PL_APP) {
            installed.app=target(p);
            strcpy(installed.alias,p->alias);
        }
        if(p->permissions&PL_THEME) installed.accent=theme_plugin_color(p->accent);
    }
    theme_plugin_set(installed.accent);
    klog("P19_ASSETS app=%d theme=%d\n",installed.app,plugin_theme_active());
}

int plugin_alias_target(void) { return installed.app; }
const char *plugin_alias_name(void) { return installed.alias; }
int plugin_theme_toggle(void) {
    return installed.accent && theme_plugin_set(plugin_theme_active() ? 0:installed.accent);
}
