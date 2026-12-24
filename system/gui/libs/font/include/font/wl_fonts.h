#pragma once
#include <font/font.h>

/* One additional face for all Wayland processes. Never re-tag system-cn.
 * font_load registers a face, font_new takes the caller-owned reference. */
static inline font_t *wl_body_cn(void) {
    const char *name = "wl-cn-400-26305be8";
    font_t *body = font_new(name, false);
    if(!body && (font_load(name, DEFAULT_SYSTEM_FONT_PATH "/wl-cn.ttf") >= 0 ||
                 font_load(name, "/home/misa/wlf/cn.ttf") >= 0))
        body = font_new(name, false);
    return body ? body : font_new("system-cn", false);
}

/* The shipped full Regular and SemiBold cmaps have identical coverage. */
static inline font_t *wl_cn_pick(font_t *body, font_t *semibold, uint32_t cp) {
    (void)cp;
    return body ? body : semibold;
}
