#define FOOT_CONFIG_TEST
#include "../foot_config.h"
#include <assert.h>

static FootPreferences load(const char *data) {
    FILE *f=fopen(".config/foot/foot.ini","w");
    assert(f && fputs(data,f)>=0 && fclose(f)==0);
    FootPreferences prefs;
    foot_preferences(prefs,".");
    assert(prefs.size==16);
    foot_preferences(prefs,getenv("HOME"));
    return prefs;
}

int main() {
    auto p=load("[main]\n font = monospace:size=18\r\n[colors-dark]\nbackground = aAbBcc\nforeground=#112233");
    assert(p.size==18 && !strcmp(p.background,"#aAbBcc") && !strcmp(p.foreground,"#112233"));
    p=load("font=mono:size=999\n[colors]\nforeground=gggggg\nbackground=12345\n[other]\nforeground=000000");
    assert(p.size==16 && !strcmp(p.foreground,"#ffffff") && !strcmp(p.background,"#242424"));
    p=load("font=mono:size=12:style=Bold\n[colors]\nforeground=332211\nbackground=112233");
    assert(p.size==12 && !strcmp(p.foreground,"#332211") && !strcmp(p.background,"#112233"));
    puts("PASS foot.ini defaults, dark colors, pixel size and invalid values");
}
