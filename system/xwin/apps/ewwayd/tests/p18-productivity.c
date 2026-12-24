#include "../productivity.h"
#include <assert.h>

int main(void) {
    clip_store_t store={0};
    clip_put(&store,"Aé中🙂",EW_APP_editor);
    clip_put(&store,"B",EW_APP_terminal);
    clip_put(&store,"Aé中🙂",EW_APP_notes);
    assert(store.count==2 && !strcmp(store.items[0],"Aé中🙂") && !strcmp(store.items[1],"B"));
    clip_put(&store,"masked",EW_APP_network);
    clip_put(&store,"untrusted",0);
    assert(store.count==2 && !strcmp(store.items[0],"Aé中🙂"));
    store.paused=1;
    clip_put(&store,"secret",EW_APP_editor);
    assert(!strcmp(store.current,"secret") && store.count==2);
    clip_clear(&store);
    assert(!store.count && store.paused && !store.current[0] && !store.items[0][0]);
    store.paused=0;
    char out[32];
    for(int i=0;i<16;i++) {
        snprintf(out,sizeof(out),"%d",i);
        clip_put(&store,out,EW_APP_editor);
    }
    assert(store.count==8 && !strcmp(store.items[7],"8") && !strcmp(store.items[0],"15"));
    assert(quick_solve("-3-2*-4/2+.25",out) && !strcmp(out,"1.25"));
    assert(quick_solve("1/3",out) && !strcmp(out,"0.333333"));
    assert(quick_solve("40/2-20",out) && !strcmp(out,"0"));
    assert(quick_solve("2+3*6",out) && !strcmp(out,"20"));
    assert(!quick_solve(".-",out) && !quick_solve("1/0",out));
    assert(!quick_solve("999999999*2",out) && !quick_solve("1+NaN",out));
    puts("PASS P18 clipboard privacy, Unicode, MRU, bounds and arithmetic");
}
