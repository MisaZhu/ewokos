#include "theme-host.h"

int main(void) {
    assert(mkdtemp(home));
    theme_init(-1);
    assert(folder(1) && !chdir(dir));
    assert(!theme_reduced());
    unsigned rev=revision;
    assert(theme_set_reduced(0) && revision==rev);
    assert(!theme_set_reduced(2));
    bad=1;
    put("{\"theme\":\"forest\"}");
    assert(!theme_set_reduced(1) && !theme_reduced());
    bad=0;
    assert(theme_set_reduced(1) && theme_reduced() && revision==rev+1);
    assert(theme_action(DESK_THEME_PREVIEW,EW_DEFAULT));
    assert(!theme_set_reduced(0) && theme_reduced());
    assert(theme_action(DESK_THEME_CANCEL,0));
    assert(theme_action(DESK_THEME_APPLY,EW_TOKYO));
    assert(theme_customize(EW_CUSTOM_ICONS,1));
    assert(theme_customize(EW_CUSTOM_RESET,0) && theme_reduced());
    assert(theme_plugin_set(0xff006424) && theme_reduced());
    put("{\"reduced\":2}");
    theme_init(-1);
    assert(active.id==EW_TOKYO && theme_reduced());
    put("{\"theme\":\"tokyo\",\"reduced\":0}");
    rev=revision;
    assert(theme_action(DESK_THEME_RELOAD,0) && !theme_reduced() && revision==rev+1);
    assert(!unlink(file) && !unlink(backup));
    assert(!chdir("..") && !rmdir("ewdesktop") && !chdir("..") && !rmdir(".config") && !chdir("/") && !rmdir(home));
    puts("PASS P30 reduced motion remains independent of theme, plugins and style resets with fallback and reload");
}
