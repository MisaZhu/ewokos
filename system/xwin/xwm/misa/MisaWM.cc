#include "MisaWM.h"
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <graph/graph_ex.h>
#include <graph/graph_png.h>
#include <x++/X.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

using namespace Ewok;

/*the tint laid over the frost. The RGB comes from the theme's frame background
  so a theme can colour the glass; the alpha is fixed here and is what makes
  the border semi-transparent. It is deliberately focus-independent: our own
  last output must be a predictable function of the frost alone, otherwise
  ensureFrost could not tell our pixels apart from fresh backdrop. graph_pixel
  keeps the opaque alpha the backdrop copy brought in, so the compositor still
  takes its opaque-ring copy path.*/
inline uint32_t MisaWM::glassTint(void) {
	uint32_t fg, bg;
	getColor(&fg, &bg, true);

	if(color_a(bg) == 255)
		return (bg & 0x88ffffff);
	return bg;
}

/*what graph_pixel(tint) writes over an opaque backdrop pixel: the exact value
  our glass leaves on the display, used to recognise our own output again*/
inline uint32_t MisaWM::blendPixel(uint32_t tint, uint32_t dst) {
	uint32_t a = color_a(tint);
	if(a == 0)
		return dst;
	uint32_t inv_a = 255 - a;
	uint32_t r = (color_r(tint)*a + color_r(dst)*inv_a) / 255;
	uint32_t g = (color_g(tint)*a + color_g(dst)*inv_a) / 255;
	uint32_t b = (color_b(tint)*a + color_b(dst)*inv_a) / 255;
	return argb(0xff, r, g, b);
}

inline bool MisaWM::decontam(graph_t* sharp, graph_t* pred, graph_t* desktop_g, xinfo_t* info,
		int gx, int gy, int gw, int gh, uint32_t tint) {
	if(gw <= 0 || gh <= 0)
		return false;
	int dw = desktop_g->w;
	bool changed = false;
	for(int py = gy; py < gy+gh; py++) {
		if(py < 0 || py >= sharp->h || info->winr.y+py < 0 || info->winr.y+py >= desktop_g->h)
			continue;
		for(int px = gx; px < gx+gw; px++) {
			if(px < 0 || px >= sharp->w || info->winr.x+px < 0 || info->winr.x+px >= desktop_g->w)
				continue;
			uint32_t disp = desktop_g->buffer[(info->winr.y+py)*dw + (info->winr.x+px)];
			uint32_t own = blendPixel(tint, pred->buffer[py*pred->w + px]);
			if(disp != own) {
				sharp->buffer[py*sharp->w + px] = disp; //painted by someone else: fresh backdrop
				changed = true;
			}
			/*else: still our own glass from last frame, carries no backdrop
			  information; keep the backdrop already cached for this pixel*/
		}
	}
	return changed;
}

MisaWM::FrostSlot* MisaWM::findFrost(ewokos_addr_t win) {
	if(win == 0)
		return NULL;
	for(int i = 0; i < MISA_FROST_SLOTS; i++)
		if(frostSlots[i].win == win)
			return &frostSlots[i];
	return NULL;
}

void MisaWM::frostSlotFree(FrostSlot* s) {
	if(s->backdropSharp != NULL) { graph_free(s->backdropSharp); s->backdropSharp = NULL; }
	if(s->frostCache != NULL) { graph_free(s->frostCache); s->frostCache = NULL; }
	if(s->shadowRight) graph_free(s->shadowRight);
	if(s->shadowBottom) graph_free(s->shadowBottom);
	s->shadowRight = s->shadowBottom = NULL;
	s->win = 0;
	s->frostX = s->frostY = s->frostW = s->frostH = 0;
	s->frostValid = false;
	s->lastUse = 0;
	s->lastDraw = 0;
}

MisaWM::FrostSlot* MisaWM::frostSlotFor(ewokos_addr_t win) {
	FrostSlot* slot = findFrost(win);
	if(slot == NULL) {
		/*claim an empty slot, else evict (and free) the least-recently-used one
		  so a busy desktop cannot pin more than MISA_FROST_SLOTS shm pairs*/
		for(int i = 0; i < MISA_FROST_SLOTS; i++) {
			if(frostSlots[i].win == 0) { slot = &frostSlots[i]; break; }
		}
		if(slot == NULL) {
			slot = &frostSlots[0];
			for(int i = 1; i < MISA_FROST_SLOTS; i++)
				if(frostSlots[i].lastUse < slot->lastUse)
					slot = &frostSlots[i];
			frostSlotFree(slot);
		}
		slot->win = win;
	}
	slot->lastUse = ++frostTick;
	return slot;
}

void MisaWM::ensureFrost(graph_t* desktop_g, xinfo_t* info) {
	/*the shadow bands only exist in winr where getWinSpace reserved them: a
	  maximized window carries none (edge to edge), and a frameless one
	  (XWIN_STYLE_NO_FRAME, like the statusbar) carries none either - its winr
	  is the workspace rect as is. Keeping the theme shadow there would size
	  the cache short of the real window and make frostRegion clip every glass
	  region (the title band included) shadow pixels short of the right edge,
	  leaving that strip unfrosted*/
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) == 0 &&
			info->state != XWIN_STATE_MAX) ? (int)xwm.theme.shadow : 0;
	int fw = (int)info->winr.w - shadow;
	int fh = (int)info->winr.h - shadow;
	if(fw <= 0 || fh <= 0)
		return;
	if(desktop_g == NULL || desktop_g->buffer == NULL)
		return;

	/*Only the pixels the glass actually shows need to be kept blurred. With a
	  1px frame edge (frostRegion early-returns on gw/gh<=1) and no client-area
	  ws_blur, the ONLY region ever read back is the title strip drawn by
	  drawTitle, so maintaining (memcmp + copy + blur) the whole window every
	  frame is ~95% waste - and ensureFrost runs twice per DRAW_FRAME (drawTitle
	  and drawFrame both call it). Limit the maintained height to the title strip
	  plus the blur bleed unless the client area is glass (alpha + ws_blur) or the
	  frame edge is thick enough to be read, both of which still need the full
	  window.*/
	int fhM = fh;
	const int pitch = frostPitch(fw);
	bool wsGlass = info->alpha && xwm.theme.wsBlur > 0 &&
			!(info->style & XWIN_STYLE_NO_WS_EFFECT);
	if(xwm.theme.frameW == 1 && !wsGlass) {
		fhM = (int)xwm.theme.titleH + 2*(int)xwm.theme.frameBlur + 2;
		if(fhM > fh)
			fhM = fh;
		if(fhM < 1)
			fhM = fh;
	}

	/*this window's own frost slot: stable across frames, so a full-screen
	  rebuild no longer frees/re-allocates the shm canvases per window*/
	FrostSlot* slot = frostSlotFor(info->win);
	if(slot == NULL)
		return;
	if(xwm.draw.serial != 0 && slot->lastDraw == xwm.draw.serial)
		return;
	slot->lastDraw = xwm.draw.serial;
	bool sameSource = slot->sourceId == xwm.draw.backdrop_id &&
			slot->sourceW == desktop_g->w && slot->sourceH == desktop_g->h &&
			slot->alpha == info->alpha &&
			memcmp(&slot->theme, &xwm.theme, sizeof(xwm.theme)) == 0;
	if(!sameSource)
		slot->frostValid = false;
	slot->sourceId = xwm.draw.backdrop_id;
	slot->sourceW = desktop_g->w;
	slot->sourceH = desktop_g->h;
	slot->theme = xwm.theme;
	slot->alpha = info->alpha;
	graph_t* backdropSharp = slot->backdropSharp;
	graph_t* frostCache = slot->frostCache;

	if(desktop_g->w == (int)info->winr.w && desktop_g->h == (int)info->winr.h) {
		/* The clean snapshot belongs to the server and is immutable during
		   DRAW_FRAME. Copy it directly into the aligned blur canvas. Only
		   the live-display path below needs an extra sharp history image. */
		if(backdropSharp != NULL) {
			graph_free(backdropSharp);
			slot->backdropSharp = NULL;
			slot->frostValid = false;
		}
		bool sameSize = frostCache && frostCache->w == pitch && frostCache->h == fhM;
		if(!sameSize) {
			if(frostCache) graph_free(frostCache);
			slot->frostValid = false;
			slot->frostCache = frostCache = frostCanvas(pitch, fhM);
			if(!frostCache) return;
		}
		if(sameSize && slot->frostValid && slot->frostW == fw &&
				slot->frostX == info->winr.x && slot->frostY == info->winr.y) {
			if(xwm.draw.frame.clean_snapshot) {
				if(slot->generation == xwm.draw.frame.backdrop_generation)
					return;
			}
			else if(info->backdrop_unchanged)
				return;
		}
		slot->generation = xwm.draw.frame.backdrop_generation;
		graph_blt(desktop_g, 0, 0, fw, fhM, frostCache, 0, 0, fw, fhM);
		blurFrost(frostCache, fw, xwm.theme.frameBlur);
		/* The tint is independent of focus. Keep the finished glass so
		   repeated client updates only copy the affected region. */
		graph_fill_rect(frostCache, 0, 0, fw, fhM, glassTint());
		slot->frostX = info->winr.x;
		slot->frostY = info->winr.y;
		slot->frostW = fw;
		slot->frostH = fhM;
		slot->frostValid = true;
		return;
	}

	bool same = slot->frostValid && frostCache != NULL && backdropSharp != NULL &&
			slot->frostX == info->winr.x && slot->frostY == info->winr.y &&
			slot->frostW == fw && slot->frostH == fh;
	if(same) {
		/*same placement: the display under the glass still holds our own last
		  output, except where a window below (or the desktop) repainted over
		  it. Accept only those overwritten pixels as backdrop and keep the
		  cached backdrop elsewhere, so our tint is never read back in.*/
		uint32_t tint = glassTint();
		int wd = (int)xwm.theme.frameW;
		if(wd <= 0)
			wd = 2;
		int th = (int)xwm.theme.titleH;
		bool changed = false;
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, 0, 0, fw, wd, tint);             //top
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, 0, fh-wd, fw, wd, tint);        //bottom
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, 0, wd, wd, fh-2*wd, tint);      //left
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, fw-wd, wd, wd, fh-2*wd, tint);  //right
		/*title band: refresh everywhere except under the opaque paint (the two
		  buttons and the centred title text), which would otherwise be read
		  back as backdrop and ghost into the glass*/
		gsize_t sz;
		font_text_size(info->title, font, xwm.theme.fontSize, (uint32_t*)&sz.w, (uint32_t*)&sz.h);
		int tx = (fw - (int)sz.w)/2;
		int strip = (th - (int)sz.h)/2;
		int bx = wd + 2*th; //right edge of the max button
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, 0, wd, fw, strip, tint);
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, bx, wd+strip, tx-bx, (int)sz.h, tint);
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, tx+(int)sz.w, wd+strip, tx, (int)sz.h, tint);
		changed |= decontam(backdropSharp, frostCache, desktop_g, info, 0, wd+strip+(int)sz.h, fw, th-strip-(int)sz.h, tint);
		if(changed) {
			/*blur FROM the sharp backdrop, never from the previous blur, so the
			  frost cannot accumulate smear frame over frame*/
			graph_blt(backdropSharp, 0, 0, fw, fh, frostCache, 0, 0, fw, fh);
			blurFrost(frostCache, fw, xwm.theme.frameBlur);
		}
		return;
	}

	if(frostCache != NULL && (frostCache->w != pitch || frostCache->h != fh)) {
		graph_free(frostCache);
		frostCache = NULL;
	}
	if(backdropSharp != NULL && (backdropSharp->w != fw || backdropSharp->h != fh)) {
		graph_free(backdropSharp);
		backdropSharp = NULL;
	}
	slot->frostCache = frostCache;
	slot->backdropSharp = backdropSharp;
	slot->frostValid = false;

	/*fresh placement: the desktop is composited bottom-to-top, so the display
	  under the window holds only what is really behind it.
	  frostCache must be shm-backed (graph_new_shm): only those canvases can
	  route to the g2d device, a plain graph_new here blurs the whole window
	  on the cpu every placement.*/
	if(backdropSharp == NULL) backdropSharp = frostCanvas(fw, fh);
	if(frostCache == NULL) frostCache = frostCanvas(pitch, fh);
	slot->backdropSharp = backdropSharp;
	slot->frostCache = frostCache;
	if(backdropSharp == NULL || frostCache == NULL) {
		if(backdropSharp != NULL) { graph_free(backdropSharp); slot->backdropSharp = NULL; }
		if(frostCache != NULL) { graph_free(frostCache); slot->frostCache = NULL; }
		return;
	}
	graph_blt(desktop_g, info->winr.x, info->winr.y, fw, fh,
			backdropSharp, 0, 0, fw, fh);
	graph_blt(backdropSharp, 0, 0, fw, fh, frostCache, 0, 0, fw, fh);
	blurFrost(frostCache, fw, xwm.theme.frameBlur);
	slot->frostX = info->winr.x;
	slot->frostY = info->winr.y;
	slot->frostW = fw;
	slot->frostH = fh;
	slot->frostValid = true;
}

void MisaWM::frostRegion(graph_t* desktop_g, graph_t* frame_g, xinfo_t* info,
		int gx, int gy, int gw, int gh, uint32_t tint, int blur) {
	(void)blur; //the blur already happened when the snapshot was taken
	if(gw <= 1 || gh <= 1)
		return;
	if(frame_g == NULL || frame_g->buffer == NULL)
		return;

	/*ensureFrost is hoisted to the callers (drawTitle/drawFrame): it does a
	  whole-window backdrop memcmp, and running it per frosted band scanned
	  the full window six times per repaint even though only the first pass
	  can ever find a change. frostCache is already valid here.*/
	(void)desktop_g;
	FrostSlot* slot = findFrost(info->win);
	if(slot == NULL || !slot->frostValid || slot->frostCache == NULL)
		return;
	/*Clip the region to what the cache actually holds, never read past it.
	  ensureFrost sizes the cache to (winr minus the shadow bands - the whole
	  winr when maximized, where no bands are reserved) and, when the client
	  area is not glass (frame_width<=1, ws_blur=0), to just the title strip. A
	  fullscreen window (NO_FRAME, no shadow band) still asks for its whole
	  client area, which overshoots the cache by the shadow margin - bailing on
	  that left the entire fullscreen glass unfrosted. Clamp instead so the
	  frost still lands everywhere the cache covers; only a fully-outside or
	  degenerate rect is dropped.*/
	if(gx < 0) { gw += gx; gx = 0; }
	if(gy < 0) { gh += gy; gy = 0; }
	if(gx + gw > slot->frostW) gw = slot->frostW - gx;
	if(gy + gh > slot->frostH) gh = slot->frostH - gy;
	if(gw <= 1 || gh <= 1)
		return;

	/*lay the cached frost into the frame, then wash it with a constant
	  translucent tint. Neither step reads the live display, so a content
	  update cannot feed the previous frame back into the glass.*/
	graph_blt(slot->frostCache, gx, gy, gw, gh, frame_g, gx, gy, gw, gh);
	/* Live-display decontamination compares against an untinted blur.
	   Snapshot caches already include the tint, including on a cache hit. */
	if(slot->backdropSharp)
		graph_fill_rect(frame_g, gx, gy, gw, gh, tint);
}

void MisaWM::drawDragFrame(graph_t* g, grect_t* r) {
	if(r->w < 4 || r->h < 4)
		return;
	int radius = xwm.theme.round;
	int stroke = (int)xwm.theme.titleH / 8;
	if(stroke < 2) stroke = 2;
	graph_fill_round(g, r->x, r->y, r->w, r->h, radius, 0x365997ff);
	graph_round(g, r->x, r->y, r->w, r->h, radius, stroke, 0xdd589eff);
	graph_round(g, r->x, r->y, r->w, r->h, radius, 1, 0xead6f1ff);
}

void MisaWM::drawShadow(graph_t*, graph_t* g, xinfo_t* info, bool top) {
	if((info->style & XWIN_STYLE_NO_FRAME) || info->state == XWIN_STATE_MAX)
		return;
	/* The mask only touches the right/bottom strips and corner squares. */
	const int inset = (int)xwm.theme.shadow + (int)xwm.theme.round;
	if(g->clip.w > 0 && g->clip.h > 0 &&
			g->clip.x + g->clip.w <= (int)info->winr.w - inset &&
			g->clip.y + g->clip.h <= (int)info->winr.h - inset)
		return;
	const uint32_t color = top ? 0x56101b36 : 0x36101b36;
	const int depth = (int)xwm.theme.shadow, rad = (int)xwm.theme.round;
	const int w = info->winr.w, h = info->winr.h;
	const int fw = w-depth, fh = h-depth;
	FrostSlot* slot = findFrost(info->win);
	/* On a full redraw xserverd clears the ring outside the workspace.
	   Only use that contract for ordinary framed windows. A clipped
	   refresh must preserve the existing outer pixels. */
	if(!slot || depth < 1 || depth > 64 || rad < 0 || rad > 128 ||
			w != g->w || h != g->h || fw < 2*rad+2 || fh < 2*rad+2 ||
			w > 8192 || h > 8192 || (g->clip.w && g->clip.h) ||
			xwm.theme.frameW != 1 || fw < (int)xwm.theme.titleH*4 ||
			info->wsr.x - info->winr.x + info->wsr.w > fw ||
			info->wsr.y - info->winr.y + info->wsr.h > fh) {
		graph_shadow_round(g, 0, 0, w, h, rad, depth, color);
		return;
	}
	/* Keep just the L-shaped shadow, in cacheable memory. Render with
	   the original geometry and translated origins so the stock kernel
	   produces exactly the same samples as a full-frame shadow. */
	const int split = h-inset;
	if(!slot->shadowRight || !slot->shadowBottom ||
			slot->shadowRight->w != inset || slot->shadowRight->h != split ||
			slot->shadowBottom->w != w || slot->shadowDepth != depth ||
			slot->shadowColor != color) {
		if(slot->shadowRight) graph_free(slot->shadowRight);
		if(slot->shadowBottom) graph_free(slot->shadowBottom);
		graph_t* right = slot->shadowRight = graph_new(NULL, inset, split);
		graph_t* bottom = slot->shadowBottom = graph_new(NULL, w, inset);
		slot->shadowDepth = depth;
		slot->shadowColor = color;
		bool ok = right && bottom && right->buffer && bottom->buffer;
		if(ok) {
			memset(right->buffer, 0, inset*split*4);
			memset(bottom->buffer, 0, w*inset*4);
			graph_shadow_round(right, inset-w, 0, w, h, rad, depth, color);
			graph_shadow_round(bottom, 0, -split, w, h, rad, depth, color);
			/* A failed internal mask allocation leaves an empty strip.
			   Never retain a failed render. */
			ok = right->buffer[(split/2)*inset+rad] && bottom->buffer[rad*w+fw/2];
		}
		if(!ok) {
			if(right) graph_free(right);
			if(bottom) graph_free(bottom);
			slot->shadowRight = slot->shadowBottom = NULL;
			graph_shadow_round(g, 0, 0, w, h, rad, depth, color);
			return;
		}
	}
	/* The rounded corners and the first outer row/column can overlap
	   client artwork and resize grips. Blend those afresh. Copy only
	   the clear exterior without reading uncached destination pixels. */
	for(int y=0; y<h; ++y) {
		int start = y < split ? w-inset : 0;
		const uint32_t* row = y < split ? slot->shadowRight->buffer+y*inset :
				slot->shadowBottom->buffer+(y-split)*w;
		uint32_t* dst = g->buffer+y*w;
		if(y > fh) {
			memcpy(dst, row, w*4);
			continue;
		}
		memcpy(dst+fw+1, row+fw+1-start, (depth-1)*4);
		for(int x=start; x<=fw; ++x) {
			if(row[x-start]) graph_pixel(g, x, y, row[x-start]);
		}
	}
}

/*the rounded-rect SDF membership used by xlauncher's drawLiquidGlass (inRound):
  a point is inside unless it lies in a corner square beyond the corner circle
  centred R in from each edge. Mirrored in float so the corner mask can sample
  it at subpixel offsets for anti-aliasing.*/
static inline bool roundSDFInside(float x, float y, float w, float h, float R) {
	float cx = w*0.5f, cy = h*0.5f;
	float dx = fabsf(x-cx) - (cx-R);
	float dy = fabsf(y-cy) - (cy-R);
	if(dx > 0 && dy > 0)
		return dx*dx + dy*dy <= R*R;
	return true;
}

/*corner mask coverage = roundSDFInside sampled 16x16 per pixel (256 alpha
  levels, quantisation below one 8-bit step), the same algorithm/density as the
  xlauncher liquid-glass slab. Each corner is evaluated as the corner of a
  2r x 2r square so the mask depends only on r and stays cached per radius;
  the dense grid then costs nothing per frame.*/
static void fillCornerMask(graph_t* mask, int corner, int r) {
	float side = (float)(2*r);
	for(int py = 0; py < r; py++) {
		for(int px = 0; px < r; px++) {
			int covered = 0;
			for(int sy = 0; sy < 16; sy++) {
				float oy = ((float)sy + 0.5f) * 0.0625f;
				float Y = (corner & 1) ? (r + py + oy) : (py + oy);
				for(int sx = 0; sx < 16; sx++) {
					float ox = ((float)sx + 0.5f) * 0.0625f;
					float X = (corner & 2) ? (r + px + ox) : (px + ox);
					if(roundSDFInside(X, Y, side, side, (float)r))
						covered++;
				}
			}
			uint32_t a = (uint32_t)(covered * 255 / 256);
			mask->buffer[py * mask->w + px] = (a << 24) | 0x00ffffff;
		}
	}
}

void MisaWM::markFrameRound(graph_t* frame_g, grect_t* fr, int r) {
	if(r <= 0)
		r = 10;

	if(roundMaskSize != r) {
		for(int i = 0; i < 4; i++) {
			if(roundMask[i] != NULL) graph_free(roundMask[i]);
			roundMask[i] = NULL;
		}
		roundMaskSize = r;
	}
	for(int i = 0; i < 4; i++) {
		if(roundMask[i] != NULL)
			continue;
		roundMask[i] = graph_new(NULL, r, r);
		if(roundMask[i] == NULL || roundMask[i]->buffer == NULL)
			return;
		fillCornerMask(roundMask[i], i, r);
	}

	graph_t* mask = roundMask[0];

	/*the corners of the frame rect fr, not of frame_g: the graph also holds
	  the right/bottom shadow bands, masking at its edges would push the
	  right/bottom corners into the shadow area*/
	mask = roundMask[0];
	graph_blt_alpha_mask(mask, 0, 0, mask->w, mask->h, frame_g, fr->x, fr->y, mask->w, mask->h);

	mask = roundMask[1];
	graph_blt_alpha_mask(mask, 0, 0, mask->w, mask->h, frame_g, fr->x, fr->y+fr->h-mask->h, mask->w, mask->h);

	mask = roundMask[2];
	graph_blt_alpha_mask(mask, 0, 0, mask->w, mask->h, frame_g, fr->x+fr->w-mask->w, fr->y, mask->w, mask->h);

	mask = roundMask[3];
	graph_blt_alpha_mask(mask, 0, 0, mask->w, mask->h, frame_g, fr->x+fr->w-mask->w, fr->y+fr->h-mask->h, mask->w, mask->h);
}

void MisaWM::drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top) {
	/*corners_only: only this window's own workspace content changed, so xserverd
	  left the decoration ring already sitting in frame_g intact (it skipped
	  clear_frame_ring) and re-blitted just the fresh content over the client
	  area. That blit overwrote the rounded corner pixels where the radius reaches
	  into the workspace, so all that is left is to redraw the 3D border arc
	  and re-cut the corners. The frost cache, the four border bands, the title, the
	  buttons and the client-area glass are all still valid and must NOT be
	  touched: re-blending the translucent glass over itself would darken it.*/
	bool contentOnly = xwm.draw.frame.content_only != 0;
	grect_t savedClip = frame_g->clip;
	if(info->corners_only || contentOnly) {
		grect_t ws = {info->wsr.x-info->winr.x, info->wsr.y-info->winr.y,
			info->wsr.w, info->wsr.h};
		/*content_only may carry a damage band: the backdrop is unchanged, so
		  the glass sheet outside the band is still valid - clip the whole
		  client-area rebuild (frost blit, tint wash, content blend, corner
		  re-cut) to the band instead of the full workspace*/
		if(contentOnly && xwm.draw.frame.damage_valid) {
			grect_t d = xwm.draw.frame.damage;
			if(grect_insect(&ws, &d))
				ws = d;
		}
		grect_t bounds = {0, 0, frame_g->w, frame_g->h};
		if(!grect_insect(&bounds, &ws) ||
				(savedClip.w > 0 && savedClip.h > 0 && !grect_insect(&savedClip, &ws)))
			return;
		frame_g->clip = ws;
	}
	if(info->corners_only) {
		if((info->style & XWIN_STYLE_NO_FRAME) == 0) {
			int round = (int)xwm.theme.round;
			if(round > 0) {
				/*the corner border must follow the ROUND silhouette (the square
				  frost bands get cut away by the mask), drawn after the content
				  blit; match the straight bands' width wd and frameBGColor tone
				  (glassTint derives its RGB from that same background color),
				  then cut with the mask last*/
				int wd = (int)xwm.theme.frameW;
				if(wd <= 0)
					wd = 2;
				graph_round_3d(frame_g, r->x, r->y, r->w, r->h, round, wd, xwm.theme.frameBGColor, false);
				markFrameRound(frame_g, r, round);
			}
		}
		drawShadow(desktop_g, frame_g, info, top);
		frame_g->clip = savedClip;
		return;
	}

	int fw = r->w;
	int fh = r->h;
	int wd = (int)xwm.theme.frameW;
	if(wd <= 0)
		wd = 2;

	uint32_t tint = glassTint();

	/* A one-pixel ring is skipped by frostRegion. drawTitle has already
	   populated its own strip. In particular a sprite or frameless client
	   with NO_WS_EFFECT needs no full-window blur. */
	bool wsGlass = info->alpha && xwm.theme.wsBlur > 0 &&
			!(info->style & XWIN_STYLE_NO_WS_EFFECT);
	if(wsGlass || (!contentOnly && wd > 1 && !(info->style & XWIN_STYLE_NO_FRAME)))
		ensureFrost(desktop_g, info);

    if(!contentOnly && (info->style & XWIN_STYLE_NO_FRAME) == 0) {
		/*the border ring: frost the four bands that make up the frame edge. The
		title band is frosted in drawTitle, which runs before this and already
		carries the title text and the buttons, so the ring stops at the title
		and never paints over it.*/
		frostRegion(desktop_g, frame_g, info, r->x, r->y, fw, wd, tint, xwm.theme.frameBlur);               //top
		frostRegion(desktop_g, frame_g, info, r->x, r->y+fh-wd, fw, wd, tint, xwm.theme.frameBlur);         //bottom
		frostRegion(desktop_g, frame_g, info, r->x, r->y+wd, wd, fh-wd*2, tint, xwm.theme.frameBlur);       //left
		frostRegion(desktop_g, frame_g, info, r->x+fw-wd, r->y+wd, wd, fh-wd*2, tint, xwm.theme.frameBlur); //right
	}

	/*the client area is glass too: the whole window sits on one frosted
	  sheet, so frost the wsr as well and lay the client's published buffer
	  back over it with alpha. Opaque content covers the glass completely and
	  looks as before; translucent content now blends over the blurred
	  backdrop instead of the raw copy prepare_win_content put here.*/
	if(wsGlass) {
		grect_t ws = {(int)info->wsr.x - (int)info->winr.x, (int)info->wsr.y - (int)info->winr.y,
				(int)info->wsr.w, (int)info->wsr.h};
		grect_t fr = {r->x, r->y, fw, fh};
		if(grect_insect(&fr, &ws) && ws.w > 0 && ws.h > 0) {
			frostRegion(desktop_g, frame_g, info, ws.x, ws.y, ws.w, ws.h, tint, xwm.theme.wsBlur);
			if(ws_g != NULL && ws_g->buffer != NULL) {
				int sx = ws.x - ((int)info->wsr.x - (int)info->winr.x);
				int sy = ws.y - ((int)info->wsr.y - (int)info->winr.y);
				graph_blt_alpha(ws_g, sx, sy, ws.w, ws.h,
						frame_g, ws.x, ws.y, ws.w, ws.h, 0xff);
			}
		}
	}

    if((info->style & XWIN_STYLE_NO_FRAME) == 0) {
		/*round the corners: draw the border arc along the ROUND silhouette FIRST
		over the frost/content (the square frost bands are cut away at the corner,
		so the arc is what carries the border there), then cut with the arc mask.
		The arc uses the straight bands' width wd and frameBGColor - the same
		background color glassTint derives the bands' RGB from - so the corner
		joins them in tone. The mask only lowers alpha (RGB kept), so it
		must be the last step: blending over already-cut pixels would re-raise
		their alpha (cov + cov*(1-cov)) and bulge the silhouette past the mask
		circle. With the mask last the edge alpha is exactly the mask coverage.
		Same geometry ewokwm uses, so the compositor's frame_alpha path applies.*/
		int round = (int)xwm.theme.round;
		if(round > 0) {
			graph_round_3d(frame_g, r->x, r->y, r->w, r->h, round, wd, xwm.theme.frameBGColor, false);
			markFrameRound(frame_g, r, round);
		}
	}
	if(contentOnly) {
		if((info->style & XWIN_STYLE_NO_FRAME) == 0 && info->state != XWIN_STATE_MAX)
			drawShadow(desktop_g, frame_g, info, top);
		frame_g->clip = savedClip;
	}
}

// FIT on this desktop means a centered, aspect-preserving cover. Scale
// once per theme load, leaving XWM to clip the excess at the display edges.
void MisaWM::drawDesktop(graph_t* g) {
	graph_t* src = desktopPattern;
	if(src && src->w > 0 && src->h > 0 && !patternFit &&
			xwm.theme.desktopPatternMode == DESKTOP_PATTERN_FIT) {
		int w = g->w, h = g->h;
		if((int64_t)w * src->h > (int64_t)h * src->w)
			h = ((int64_t)w * src->h + src->w - 1) / src->w;
		else
			w = ((int64_t)h * src->w + src->h - 1) / src->h;
		if(w != src->w || h != src->h) {
			graph_t* scaled = graph_new_shm(w, h);
			if(scaled) {
				graph_scale_fit_tof(src, scaled);
				desktopPattern = scaled;
				graph_free(src);
			}
		}
		patternFit = true;
	}
	XWM::drawDesktop(g);
}

void MisaWM::drawTitle(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	ensureFrost(desktop_g, info);
	frostRegion(desktop_g, g, info, r->x, r->y, r->w, r->h, glassTint(), xwm.theme.frameBlur);
	graph_fill_rect(g, r->x, r->y, r->w, r->h, top ? 0xbaf6f8ff : 0xa6dfe4f3);
	graph_line(g, r->x, r->y, r->x+r->w-1, r->y, 0x88ffffff);
	graph_line(g, r->x, r->y+r->h-1, r->x+r->w-1, r->y+r->h-1, 0x22112440);
	/*held title: an extra dark tint pass so the press reads on the glass*/
	if(xwm.pressed == XWM_PRESS_TITLE)
		frostRegion(desktop_g, g, info, r->x, r->y, r->w, r->h, 0x60000000, 0);

	gsize_t sz;
	font_text_size(info->title, font, xwm.theme.fontSize, (uint32_t*)&sz.w, (uint32_t*)&sz.h);
	int left = (info->style & XWIN_STYLE_NO_RESIZE) ? r->h : 5*r->h/2;
	int pw = (r->w-sz.w)/2;
	if(pw < left) pw = left;
	grect_t prev = g->clip;
	grect_t title = {r->x+left, r->y, r->w-left-r->h/4, r->h};
	if(title.w > 0 && (prev.w <= 0 || prev.h <= 0 || grect_insect(&prev, &title))) {
		g->clip = title;
		graph_draw_text_font(g, r->x+pw, r->y+(r->h-sz.h)/2, info->title, font,
			xwm.theme.fontSize, top ? 0xff16233a : 0xff526077);
		g->clip = prev;
	}
}

void MisaWM::getClose(xinfo_t* info, grect_t* rect) {
	XWM::getTitle(info, rect);
	rect->x += rect->h/5;
	rect->w = rect->h*7/10;
}

void MisaWM::getMin(xinfo_t* info, grect_t* rect) {
	getClose(info, rect);
	rect->x += rect->w;
	if(!info->is_main || (info->style & XWIN_STYLE_NO_RESIZE))
		rect->w = 0;
}

void MisaWM::getMax(xinfo_t* info, grect_t* rect) {
	getClose(info, rect);
	rect->x += rect->w * (info->is_main ? 2 : 1);
}

void MisaWM::drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	/*no visible grip: the corner stays clean glass. getResize still
	  supplies the hit area, so dragging the corner resizes as before*/
	(void)g; (void)info; (void)r; (void)top;
}

static void drawControl(graph_t* g, grect_t* r, bool top, uint32_t color) {
	int x = r->x+r->w/2, y = r->y+r->h/2, radius = r->h*22/100;
	graph_fill_circle(g, x, y, radius+1, 0x240b1224);
	graph_fill_circle(g, x, y, radius, top ? color : 0xffafb5c3);
}

void MisaWM::drawMin(graph_t* g, xinfo_t*, grect_t* r, bool top) {
	drawControl(g, r, top, xwm.pressed == XWM_PRESS_MIN ? 0xff686f7c : 0xffffbd39);
}

void MisaWM::drawMax(graph_t* g, xinfo_t*, grect_t* r, bool top) {
	drawControl(g, r, top, xwm.pressed == XWM_PRESS_MAX ? 0xff686f7c : 0xff27c65b);
}

void MisaWM::drawClose(graph_t* g, xinfo_t*, grect_t* r, bool top) {
	drawControl(g, r, top, xwm.pressed == XWM_PRESS_CLOSE ? 0xff686f7c : 0xffff5c59);
}

void MisaWM::releaseWindow(ewokos_addr_t win) {
	for(int i = 0; i < MISA_FROST_SLOTS; i++)
		if(win == 0 || frostSlots[i].win == win)
			frostSlotFree(&frostSlots[i]);
}

void MisaWM::updateTheme(bool loadFromX) {
	releaseWindow(0);
	XWM::updateTheme(loadFromX);
}

MisaWM::~MisaWM(void) {
	for(int i = 0; i < 4; i++)
		if(roundMask[i] != NULL) graph_free(roundMask[i]);
	for(int i = 0; i < MISA_FROST_SLOTS; i++)
		frostSlotFree(&frostSlots[i]);
}

MisaWM::MisaWM(void) {
	memset(roundMask, 0, sizeof(roundMask));
	memset(frostSlots, 0, sizeof(frostSlots));
	xwm.retained_decorations = true;
	roundMaskSize = 0;
	for(int i = 0; i < MISA_FROST_SLOTS; i++) {
		frostSlots[i].win = 0;
		frostSlots[i].backdropSharp = NULL;
		frostSlots[i].frostCache = NULL;
		frostSlots[i].frostX = frostSlots[i].frostY = 0;
		frostSlots[i].frostW = frostSlots[i].frostH = 0;
		frostSlots[i].frostValid = false;
		frostSlots[i].lastUse = 0;
	}
	frostTick = 0;
	xwm.theme.desktopBGColor = 0xff555588;
	xwm.theme.desktopFGColor = 0xff8888aa;
	xwm.theme.frameBGColor = 0xffe8eef7;
	xwm.theme.frameFGColor = 0xff202428;
	xwm.theme.titleH = 24;
}
