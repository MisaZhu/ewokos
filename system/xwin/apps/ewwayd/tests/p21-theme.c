#include "theme-host.h"

static void colors(const char *text) {
    FILE *f=fopen("colors.toml","w");
    assert(f && fputs(text,f)>=0 && !fclose(f));
}

int main(void) {
    assert(mkdtemp(home));
    theme_init(-1);
    assert(active.id==EW_FOREST && active.dark && active.accent==0xff9ccfa6);
    assert(folder(1) && !chdir(dir));
    assert(!theme_action(DESK_THEME_PREVIEW,EW_CUSTOM));
    const char *valid="# Omarchy colour subset\r\nbackground = \"#101010\"\n"
        "foreground=\"#f0f0f0\" # text\naccent=\"#d7eabc\"\n"
        "cursor=\"#88ffff\"\nselection_background=\"#686868\"\n"
        "selection_foreground=\"#ffffff\"\ncolor15 = \"#ffffff\"";
    colors(valid);
    assert(theme_action(DESK_THEME_PREVIEW,EW_CUSTOM));
    assert(active.dark && active.on_accent==0xff000000 && ew_selection_ink(&active)==0xffffffff);
    assert(theme_action(DESK_THEME_CANCEL,0) && active.id==EW_FOREST);
    assert(theme_action(DESK_THEME_APPLY,EW_CUSTOM));
    ew_theme_t before=active;
    put("{bad");
    assert(!unlink("colors.toml"));
    theme_init(-1);
    assert(!memcmp(&active,&before,sizeof(active)) && theme_saved_dark());
    assert(theme_action(DESK_THEME_PREVIEW,EW_TOKYO) && active.bg==0xff1a1b26);
    assert(theme_action(DESK_THEME_CANCEL,0) && !memcmp(&active,&before,sizeof(active)));
    unsigned rev=revision;
    const char *bad_input[]={"\naccent=\"#ffaabb\"","\ncolor16=\"#ff00aa\"","\ncmd=\"#ff00aa\"",
        "\n[extra]","\ncolor0=\"#zzzzzz\"","\ncolor0=\"#fffff","\ncolor0=\"#aaaaaa\";x"};
    for(unsigned i=0;i<sizeof(bad_input)/sizeof(*bad_input);i++) {
        char buf[512];
        snprintf(buf,sizeof(buf),"%s%s",valid,bad_input[i]);
        colors(buf);
        assert(!theme_action(DESK_THEME_APPLY,EW_CUSTOM) && revision==rev);
    }
    char longfile[LIMIT+2];
    strcpy(longfile,valid);
    memset(longfile+strlen(valid),' ',LIMIT+1-strlen(valid));
    longfile[LIMIT+1]=0;
    colors(longfile);
    assert(!theme_action(DESK_THEME_PREVIEW,EW_CUSTOM));
    longfile[LIMIT]=0;
    colors(longfile);
    assert(theme_action(DESK_THEME_PREVIEW,EW_CUSTOM));
    memcpy(longfile+LIMIT-8,"\ncolor2=",8);
    colors(longfile);
    assert(!theme_action(DESK_THEME_PREVIEW,EW_CUSTOM));
    colors("background=\"#ffffff\"\nforeground=\"#131313\"\naccent=\"#006633\"");
    assert(theme_action(DESK_THEME_APPLY,EW_CUSTOM) && !theme_saved_dark());
    assert(theme_action(DESK_THEME_APPLY,EW_NORD) && active.bg==0xff2e3440);
    theme_init(-1);
    assert(active.id==EW_NORD && !saved.mask);
    assert(!unlink("colors.toml") && !unlink(file) && !unlink(backup));
    assert(!chdir("..") && !rmdir("ewdesktop") && !chdir("..") && !rmdir(".config") && !chdir("/") && !rmdir(home));
    puts("PASS P21 colour subset, dual foreground contrast, bounds, cancel, restart and preset restoration");
}
