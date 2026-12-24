#include "theme-host.h"
#include "../plugin-assets.c"

int main(void) {
    assert(mkdtemp(home));
    theme_init(0);
    assert(theme_action(DESK_THEME_APPLY,EW_ENDOR));
    assert(!chdir(dir));
    put("{\"theme\":\"endor\",\"accent\":\"#226644\",\"gap\":9}");
    assert(theme_action(DESK_THEME_RELOAD,0));
    ew_theme_t before=active;
    plugin_t p={.enabled=1,.permissions=PL_APP|PL_THEME|PL_CLOCK,
        .alias="Notebook",.app="notes",.accent="#935322"};
    assert(plugins_assets_validate(&p));
    plugins_assets_set(&p);
    assert(plugin_alias_target()==EW_APP_notes && !strcmp(plugin_alias_name(),"Notebook"));
    assert(plugin_theme_active() && active.accent==0xff935322 && active.gap==9);
    assert(theme_action(DESK_THEME_PREVIEW,EW_DEFAULT) && active.preview);
    assert(theme_action(DESK_THEME_CANCEL,0) && active.accent==0xff935322);
    assert(plugin_theme_toggle() && !memcmp(&before,&active,sizeof(before)));
    assert(plugin_theme_toggle() && active.accent==0xff935322);
    assert(theme_action(DESK_THEME_PREVIEW,EW_DEFAULT));
    plugins_assets_set(NULL);
    assert(active.preview && active.id==EW_DEFAULT);
    assert(!plugin_theme_active() && !plugin_theme_toggle() && !plugin_alias_target());
    assert(theme_action(DESK_THEME_CANCEL,0) && !memcmp(&before,&active,sizeof(before)));
    strcpy(p.accent,"#ffcccc");
    plugins_assets_set(&p);
    assert(active.dark && active.on_accent==0xff000000 && active.accent==0xffffcccc);
    p.fault=1;
    plugins_assets_set(&p);
    assert(!plugin_alias_target() && !plugin_theme_active());
    assert(!memcmp(&before,&active,sizeof(before)));
    p.fault=0;
    p.permissions=PL_APP;
    assert(!plugins_assets_validate(&p));
    p.permissions=PL_THEME;
    assert(!plugins_assets_validate(&p));
    p.permissions=PL_APP|PL_THEME;
    strcpy(p.accent,"#x12345");
    assert(!plugins_assets_validate(&p));
    strcpy(p.accent,"#935322");
    strcpy(p.app,"desktop");
    assert(!plugins_assets_validate(&p));
    strcpy(p.app,"/bin/shell");
    assert(!plugins_assets_validate(&p));
    strcpy(p.app,"notes");
    strcpy(p.alias,"eDiToR");
    assert(!plugins_assets_validate(&p));
    strcpy(p.alias,"Go;run");
    assert(!plugins_assets_validate(&p));
    memset(p.alias,'a',sizeof(p.alias));
    assert(!plugins_assets_validate(&p));
    theme_init(0);
    assert(!memcmp(&before,&active,sizeof(before)));
    assert(!unlink(file) && !unlink(backup));
    assert(!chdir("..") && !rmdir("ewdesktop") && !chdir("..") && !rmdir(".config") && !chdir("/") && !rmdir(home));
    puts("PASS alias validation, permission checks, contrast, preview, revocation and preserved user theme");
}
