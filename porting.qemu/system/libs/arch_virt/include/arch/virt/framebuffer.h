#ifndef virt_FRAMEBUFFER_H
#define virt_FRAMEBUFFER_H

#include <ewoksys/dispinfo.h>

#define VIRT_FB_DAMAGE_MAX 4
typedef struct {
    uint32_t x, y, w, h;
} virt_fb_rect_t;
uint32_t virt_fb_publish_damage(const void* src, uint32_t size,
        const virt_fb_rect_t* rects, uint32_t count);
uint32_t virt_fb_publish(const void* src, uint32_t size);
disp_info_t* virt_get_fbinfo(void);
int32_t virt_fb_init(uint32_t w, uint32_t h, uint32_t dep);

#endif
