#include <assert.h>
#include <stdio.h>
#include "../shortcuts.h"

int main(void) {
    keymap_t map;
    int a,b;
    shortcut_defaults(&map);
    for(int i=1;i<P17_ACTION_LIMIT;i++) assert(map.map[i].key);
    assert(shortcut_parse("{}", &map,&a,&b));
    assert(!shortcut_parse("{\"editor\":\"Alt+Enter\"}", &map,&a,&b) && a && b);
    assert(shortcut_parse("{\"editor\":\"Alt+Enter\", \"terminal\":\"Alt+E\"}", &map,&a,&b));
    assert(!shortcut_parse("{\"editor\":\"Alt+Ctrl+T\"}", &map,&a,&b) && a && b);
    assert(!chord("Super+L") && !chord("Ctrl+Alt+L") && !chord("Ctrl+Alt+S"));
    assert(!chord("Alt+Shift+H") && !chord("Alt+P") && !chord("Ctrl+Space"));
    assert(!chord("Alt+Alt+E") && !chord("A") && !chord("Ctrl+Alt+Space"));
    assert(chord("Super+Space") && chord("Alt+Ctrl+T")==chord("Ctrl+Alt+T"));
    const char *bad[]={"","{","{ }x","{\"bad\":\"Alt+E\"}","{\"editor\":\"E\"}",
        "{\"editor\":\"None\",}","{\"editor\":\"None\",\"editor\":\"None\"}"};
    for(unsigned i=0;i<sizeof(bad)/sizeof(*bad);i++)
        assert(!shortcut_parse(bad[i],&map,&a,&b));
    shortcut_defaults(&map);
    assert(shortcut_parse("{\"editor\":\"None\",\"terminal\":\"None\"}",&map,&a,&b));
    puts("PASS P17 default shortcuts, conflicts, swaps, reserved, malformed and disabled chords");
}
