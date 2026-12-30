#ifndef DISPLAYD_H
#define DISPLAYD_H

#include <stdint.h>
#include <stddef.h>
#include <ewoksys/dispinfo.h>
#include <graph/graph_ex.h>
#include <ewoksys/proto.h>


#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t  (*flush)(const disp_info_t* fbinfo, const graph_t* g);
    /* optional: driver-side rotation. When set (and not zoomed), libfbdisplayd
     * hands over the un-rotated source graph so the driver can rotate
     * into a cacheable intermediate buffer and then copy to the NC
     * scan-out buffer in a single sequential pass (maximum write-combine
     * efficiency on non-cacheable framebuffer mappings). */
    uint32_t  (*flush_rotate)(const disp_info_t* fbinfo, const graph_t* g, int rotate);
    int32_t   (*init)(uint32_t w, uint32_t h, uint32_t dep);
    int32_t   (*read)(uint8_t *buf, uint32_t size);
    disp_info_t* (*get_info)(void);
    void      (*splash)(graph_t* g, const char* logo);

    int32_t (*check_poll_events)(void);
    int (*step_loop)(void);
} displayd_t;

extern int fbdisplayd_run(displayd_t* fbdisplayd, const char* mnt_name,
    uint32_t def_w,
    uint32_t def_h,
    const char* conf_file,
    uint32_t display_index);

/* Generic flush_rotate implementation: rotates the un-rotated client
 * frame (32bpp) into a cacheable intermediate buffer, then copies to
 * fbinfo->pointer with a sequential memcpy so Normal-NC write-combine
 * buffers merge the stores into optimal DRAM bursts. Only suitable for
 * drivers whose flush is a plain memory blit into fbinfo->pointer (NOT
 * for SPI/command push panels). Returns bytes written, or 0 (caller
 * falls back to the generic path). */
extern uint32_t fbdisplayd_rotate_to(const disp_info_t* fbinfo, const graph_t* g, int rotate);

/* Opt-in partial flush. Once registered, libfbdisplayd pushes only the rects the
 * client declared through display_set_dirty() instead of the whole frame. It is
 * a separate registration (not a displayd_t field) because several drivers leave
 * the tail of their displayd_t uninitialised. Only used when no rotation and no
 * zoom is active; returning 0 makes libfbdisplayd fall back to a full flush. */
extern void fbdisplayd_set_flush_rect(uint32_t (*flush_rect)(const disp_info_t* fbinfo,
		const graph_t* g, const grect_t* r));

/* Generic flush_rect implementation for drivers whose flush is a plain
 * memory blit into fbinfo->pointer (32bpp and 16bpp, pitch aware). NOT for
 * SPI/command push panels. Returns bytes written, or 0 when the geometry
 * does not allow it. */
extern uint32_t fbdisplayd_flush_rect_to(const disp_info_t* fbinfo, const graph_t* g, const grect_t* r);

/* Opt-in dev.cmd handler (see the `devcmd` tool), for panel side knobs like
 * the backlight that have no place in the fbinfo/fcntl API. Like
 * fbdisplayd_set_flush_rect() this is a separate registration (not a displayd_t field)
 * because several drivers leave the tail of their displayd_t uninitialised. The
 * returned string is malloc'ed and freed by the caller; NULL means the
 * command is not supported. */
extern void fbdisplayd_set_dev_cmd(char* (*dev_cmd)(int from_pid, int argc, char** argv));
/* Opt-in custom dev_cntl dispatcher for vendor commands not used by the
 * generic display control interface. Return 0 when handled, -1 otherwise. */
extern void fbdisplayd_set_dev_cntl(int (*dev_cntl)(int cmd, proto_t* in, proto_t* out));

/* Enable/disable direct g2d scan-out blits into the framebuffer.  Drivers
 * that need a CPU pixel pass (e.g. software brightness scaling) can disable
 * the g2d scan-out path so all pushes go through their flush hooks. */
extern void fbdisplayd_set_g2d_scanout(int enable);

/* Opt-in atomic page-flip, used ONLY for full-frame pushes. flip_begin()
 * must make the back buffer safe to draw into (wait out any pending flip)
 * and retarget get_info() at it; libfbdisplayd then re-reads the fbinfo
 * snapshot and pushes a FULL frame (dirty rects cannot be honoured on a
 * flip: the back buffer holds the frame from two flips ago). Dirty-rect
 * pushes (cursor, partial repaints) stay on the legacy rect path into the
 * scanned front buffer, so they never pay the flip wait or a full copy.
 * flip_commit() presents the back buffer atomically (hardware page-flip
 * at vblank) and is only called when the push wrote pixels; the library
 * re-reads the fbinfo snapshot afterwards so a failed commit (driver
 * restores the front) keeps legacy pushes on the scanned buffer.
 * flip_begin returning non-zero keeps the legacy single-buffer push for
 * that frame. Separate registration for the same reason as
 * fbdisplayd_set_flush_rect(). NULL hooks = legacy behaviour. */
extern void fbdisplayd_set_page_flip(int (*flip_begin)(void), void (*flip_commit)(void));

/* Cap physical scan-out pushes to the panel refresh period (microseconds,
   0 = unthrottled). Drivers that discovered the actual timing (EDID/DCP)
   call this once; the gate coalesces/delays pushes inside do_flush so the
   final onscreen frame rate never exceeds the panel refresh, independent of
   how fast clients or the compositor produce frames. */
extern void fbdisplayd_set_frame_period_us(uint32_t period_us);

/* Re-push the frame the client last drew, without waiting for it to redraw.
 * Needed by drivers whose dev.cmd changes how pixels reach the panel (a
 * contrast LUT, say), since on a static screen the next client flush may
 * never come. Returns 0 on success, -1 when there is no frame yet. */
extern int fbdisplayd_refresh(void);

#ifdef __cplusplus
}
#endif

#endif
