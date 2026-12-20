#ifndef virt_FRAMEBUFFER_H
#define virt_FRAMEBUFFER_H

#include <ewoksys/dispinfo.h>

uint32_t virt_fb_publish(const void* src, uint32_t size);
disp_info_t* virt_get_fbinfo(void);
int32_t virt_fb_init(uint32_t w, uint32_t h, uint32_t dep);

#endif
