#pragma once
#include "app-registry.h"

/* Minimum client area in dp. Aspect is a preference, not a resize lock.
 * Split against the actual minimum after applying xdg size constraints. */
typedef struct {
    int min_w,min_h,aspect_w,aspect_h,compact,tile,floating;
} app_layout_t;

static inline app_layout_t app_layout(unsigned id) {
    switch(id) {
    case EW_APP_notes:    return (app_layout_t){320,200,7,5,1,1,0};
    case EW_APP_files:
    case EW_APP_editor:
    case EW_APP_images:   return (app_layout_t){360,220,4,3,1,1,0};
    case EW_APP_terminal: return (app_layout_t){360,200,4,3,1,1,0};
    case EW_APP_settings: return (app_layout_t){420,230,4,3,1,1,0};
    case EW_APP_browser:  return (app_layout_t){420,240,4,3,1,1,0};
    case EW_APP_media:    return (app_layout_t){480,360,16,9,1,1,0};
    case EW_APP_network:  return (app_layout_t){440,350,4,3,1,1,0};
    case EW_APP_activity: return (app_layout_t){560,440,4,3,0,1,0};
    case EW_APP_gallery:  return (app_layout_t){640,460,16,9,0,1,0};
    case EW_APP_calendar: return (app_layout_t){440,500,1,1,0,1,1};
    case EW_APP_counter:  return (app_layout_t){360,420,8,9,0,1,1};
    case EW_APP_calc:     return (app_layout_t){320,428,5,6,0,0,1};
    case EW_APP_palette:  return (app_layout_t){360,260,4,3,0,0,1};
    case EW_APP_gomoku:   return (app_layout_t){640,500,1,1,0,0,1};
    case EW_APP_desktop:  return (app_layout_t){640,480,5,3,0,0,1};
    default:              return (app_layout_t){320,200,4,3,1,1,0};
    }
}
