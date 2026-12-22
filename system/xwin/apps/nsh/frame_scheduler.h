#ifndef NSH_FRAME_SCHEDULER_H
#define NSH_FRAME_SCHEDULER_H
#include <stdbool.h>
#include <stdint.h>

/* Same bit assignments as runtime.js. A classified write may have no
 * subscribers. Such writes do not mask any other pending invalidation. */
enum {
    FRAME_COMPONENT=1, FRAME_LAYOUT=2, FRAME_TRANSFORM=4, FRAME_PAINT=8,
    FRAME_UNUSED=16, FRAME_VISUAL=15
};

typedef struct {
    unsigned flags;
    bool painted;
} nsh_frame_t;

static inline void nsh_invalidate(nsh_frame_t *frame, unsigned flags) {
    frame->flags |= flags & FRAME_VISUAL;
}

/* The repaint callback is the only reliable acknowledgement that libx
 * obtained the graph. Clear before JS, so writes during render survive. */
static inline void nsh_begin_paint(nsh_frame_t *frame) {
    frame->flags=0;
    frame->painted=true;
}

static inline bool nsh_can_submit(const nsh_frame_t *frame, bool visible, bool pending) {
    return frame->flags && !frame->painted && visible && !pending;
}

/* bridge.c already bounds legacy post-render passes. Explicitly queued
 * work belongs to the next frame even when that fallback cap is reached. */
static inline bool nsh_continue_paint(nsh_frame_t *frame, bool legacy) {
    if(legacy)nsh_invalidate(frame,FRAME_COMPONENT);
    return frame->flags!=0;
}
#endif
