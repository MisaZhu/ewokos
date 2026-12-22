#ifndef X_SERVER_DAMAGE_H
#define X_SERVER_DAMAGE_H
/* Snapshot once after the update acquire. shmat maps whole pages in EwokOS.
 * Never follow the extension across a 4K boundary even for a forged tag. */
static inline bool x_damage_read(const xinfo_t* info, xdamage_t* output,
        uint32_t previous, uint32_t available) {
    if(available < sizeof(*info)+sizeof(*output))return false;
    xdamage_t input;
    memcpy(&input,info+1,sizeof(input));
    if(!input.version || input.count<2 || input.count>X_DAMAGE_MAX ||
        (previous && input.version!=(previous==UINT32_MAX?1:previous+1)))
        return false;
    grect_t ws=info->wsr, box=info->ws_damage;
    if(ws.w<=0 || ws.h<=0)return false;
    int x=ws.w, y=ws.h, right=0, bottom=0;
    for(uint32_t i=0;i<input.count;i++){
        grect_t r=input.rects[i];
        if(r.x<0 || r.y<0 || r.w<=0 || r.h<=0 ||
                r.x>ws.w-r.w || r.y>ws.h-r.h)return false;
        if(r.x<x)x=r.x;
        if(r.y<y)y=r.y;
        if(r.x+r.w>right)right=r.x+r.w;
        if(r.y+r.h>bottom)bottom=r.y+r.h;
        /* Overlap would blend a translucent decoration twice. */
        for(uint32_t j=0;j<i;j++){
            grect_t b=input.rects[j];
            if(b.x<r.x+r.w && b.y<r.y+r.h &&
                    r.x<b.x+b.w && r.y<b.y+b.h)return false;
        }
    }
    if(x!=box.x || y!=box.y || right-x!=box.w || bottom-y!=box.h)return false;
    *output=input;
    return true;
}
#endif
