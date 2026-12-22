#ifndef X_FLIP_DAMAGE_H
#define X_FLIP_DAMAGE_H

/* Only publish damage for a retained workspace and an already initialized
 * handoff. Remapping either attachment forces damage_full at attach time.
 * The client owns both buffers under painting_lock after UPDATE release. */
static inline bool flip_damage_valid(const grect_t *r, int w, int h) {
    return r && r->x >= 0 && r->y >= 0 && r->w > 0 && r->h > 0 &&
        r->w <= w && r->h <= h && r->x <= w-r->w && r->y <= h-r->h;
}

static inline bool flip_can_patch(const xwin_t *win, int w, int h) {
    return win->damage_staged && !win->damage_full && !win->direct_frame_valid &&
        win->xinfo->front_index == 1 &&
        win->damage_ws_g_id == win->xinfo->ws_g_shm_id &&
        win->ws_g_shm_id == win->xinfo->ws_g_shm_id &&
        win->ws_g2_shm_id == win->xinfo->ws_g2_shm_id &&
        flip_damage_valid(&win->damage_rect,w,h);
}
#endif
