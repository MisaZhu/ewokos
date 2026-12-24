#include "theme-host.h"

int main(void) {
    assert(mkdtemp(home));
    theme_init(-1);
    assert(folder(1) && !chdir(dir));
    assert(theme_customize(EW_CUSTOM_WALLPAPER,2));
    assert(theme_customize(EW_CUSTOM_ICONS,0));
    assert(theme_customize(EW_CUSTOM_FONT,1));
    assert(active.id==EW_FOREST && active.font==1 && !active.icons && active.wallpaper==2);
    ew_theme_t initial=active;
    unsigned rev=revision;
    assert(!theme_customize(EW_CUSTOM_WALLPAPER,3) && !theme_customize(EW_CUSTOM_FONT,2));
    assert(!theme_customize(0,1) && !theme_customize(5,0) && !theme_customize(EW_CUSTOM_RESET,1));
    assert(!theme_customize(EW_CUSTOM_ICONS,(unsigned)-1));
    bad=1;
    assert(!theme_customize(EW_CUSTOM_WALLPAPER,1));
    bad=0;
    assert(rev==revision && !memcmp(&active,&initial,sizeof(initial)));
    put("{broken");
    theme_init(-1);
    assert(!memcmp(&active,&initial,sizeof(initial)));
    assert(theme_action(DESK_THEME_PREVIEW,EW_TOKYO));
    assert(!theme_customize(EW_CUSTOM_RESET,0));
    assert(theme_action(DESK_THEME_CANCEL,0));
    assert(!memcmp(&active,&initial,sizeof(initial)));
    assert(theme_plugin_set(0xff006424));
    assert(theme_customize(EW_CUSTOM_WALLPAPER,1));
    assert(active.wallpaper==1 && plugin_theme_active() && active.accent==0xff006424);
    assert(theme_plugin_set(0) && active.id==EW_FOREST);
    FILE *f=fopen("colors.toml","w");
    assert(f && fputs("background=\"#ffffff\"\nforeground=\"#101010\"\naccent=\"#006633\"\n",f)>=0 && !fclose(f));
    assert(theme_action(DESK_THEME_APPLY,EW_CUSTOM));
    assert(active.wallpaper==1 && !active.icons && active.font);
    assert(!unlink("colors.toml"));
    assert(theme_action(DESK_THEME_APPLY,EW_FOREST));
    theme_init(-1);
    assert(active.wallpaper==1 && !active.icons && active.font);
    assert(theme_customize(EW_CUSTOM_RESET,0));
    assert(!memcmp(&active,&palettes[EW_FOREST],sizeof(active)));
    assert(!unlink(file) && !unlink(backup));
    assert(!chdir("..") && !rmdir("ewdesktop") && !chdir("..") && !rmdir(".config") && !chdir("/") && !rmdir(home));
    puts("PASS P25 bounded style edits, reset, ownership, restart, preview and plugin isolation");
}
