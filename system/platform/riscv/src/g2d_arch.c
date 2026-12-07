#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <ewoksys/ewokdef.h>

/* riscv has no SIMD baseline and no hardware 2D engine (QEMU virt): every
   arch_g2d_* entry point is a plain scalar C engine working on the virtual
   buffer, so the *_phy arguments are ignored (callers pass 0). the blend,
   clip, scale and box-blur math is kept identical to the x86/aarch64 back
   ends and to the libgraph *_cpu references, so enabling ARCH_BOOST later
   (or adding an RVV engine) is a drop-in change. */

/* scalar per-pixel blend, same math as the C reference: effective alpha
   (src_a * alpha) >> 8 is applied by the callers, then the /255 blend.
   A fully transparent dest carries no colour (its RGB is usually zeroed
   by alpha masks), so blending against it would darken the source: take
   the source colour with the effective alpha instead, same as
   graph_pixel_argb_raw. */
static inline uint32_t g2d_blend_argb_scalar(uint32_t dst_color, uint8_t a,
		uint8_t r, uint8_t g, uint8_t b) {
	uint32_t oa = (dst_color >> 24) & 0xff;
	if(oa == 0)
		return ((uint32_t)a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
	uint32_t dr = (dst_color >> 16) & 0xff;
	uint32_t dg = (dst_color >> 8) & 0xff;
	uint32_t db = dst_color & 0xff;
	uint32_t inv_a = 255 - a;

	oa = oa + (255 - oa) * a / 255;
	dr = (r * a + dr * inv_a) / 255;
	dg = (g * a + dg * inv_a) / 255;
	db = (b * a + db * inv_a) / 255;
	return (oa << 24) | (dr << 16) | (dg << 8) | db;
}

/* proportional clip of a src->dst blit against both buffer bounds, keeping
   the src/dst rects in lock-step (same helper the other arch back ends use).
   returns 0 when nothing is left to draw. */
static int g2d_blt_clip(int32_t src_w, int32_t src_h,
		int32_t* sx, int32_t* sy, int32_t* sw, int32_t* sh,
		int32_t dst_w, int32_t dst_h,
		int32_t* dx, int32_t* dy, int32_t* dw, int32_t* dh) {
	/* cut left/top of source, adjust destination proportionally */
	if(*sx < 0) {
		int32_t cut = (int32_t)((int64_t)(-*sx) * *dw / *sw);
		*dx += cut; *dw -= cut;
		*sw += *sx; *sx = 0;
	}
	if(*sy < 0) {
		int32_t cut = (int32_t)((int64_t)(-*sy) * *dh / *sh);
		*dy += cut; *dh -= cut;
		*sh += *sy; *sy = 0;
	}
	/* cut right/bottom of source */
	if(*sx + *sw > src_w) {
		int32_t over = *sx + *sw - src_w;
		int32_t cut = (int32_t)((int64_t)over * *dw / *sw);
		*dw -= cut;
		*sw -= over;
	}
	if(*sy + *sh > src_h) {
		int32_t over = *sy + *sh - src_h;
		int32_t cut = (int32_t)((int64_t)over * *dh / *sh);
		*dh -= cut;
		*sh -= over;
	}
	if(*sw <= 0 || *sh <= 0 || *dw <= 0 || *dh <= 0)
		return 0;

	/* cut left/top of destination, adjust source proportionally */
	if(*dx < 0) {
		int32_t cut = (int32_t)((int64_t)(-*dx) * *sw / *dw);
		*sx += cut; *sw -= cut;
		*dx += cut; *dw -= cut;
	}
	if(*dy < 0) {
		int32_t cut = (int32_t)((int64_t)(-*dy) * *sh / *dh);
		*sy += cut; *sh -= cut;
		*dy += cut; *dh -= cut;
	}
	/* cut right/bottom of destination */
	if(*dx + *dw > dst_w) {
		int32_t over = *dx + *dw - dst_w;
		int32_t cut = (int32_t)((int64_t)over * *sw / *dw);
		*dw -= over;
		*sw -= cut;
	}
	if(*dy + *dh > dst_h) {
		int32_t over = *dy + *dh - dst_h;
		int32_t cut = (int32_t)((int64_t)over * *sh / *dh);
		*dh -= over;
		*sh -= cut;
	}
	return (*sw > 0 && *sh > 0 && *dw > 0 && *dh > 0);
}

/* one source pixel over one destination pixel with a constant global alpha,
   bit-identical to graph_blt_alpha_cpu's 1:1 path: effective alpha is
   (src_a * alpha) >> 8 (exactly 255 for a fully opaque source pixel when
   alpha == 0xff, matching the reference's opaque-copy shortcut), an
   effective alpha of 0 leaves the destination untouched, and a fully
   transparent destination takes the source RGB with the effective alpha. */
static inline uint32_t g2d_blt_alpha_px(uint32_t dst_color, uint32_t color, uint32_t alpha) {
	uint32_t src_a = (color >> 24) & 0xff;
	uint32_t sa;

	if(src_a == 0)
		return dst_color;
	if(alpha == 0xff && src_a == 0xff)
		return color;

	sa = (src_a * alpha) >> 8;
	if(sa == 0)
		return dst_color;

	return g2d_blend_argb_scalar(dst_color, (uint8_t)sa,
			(uint8_t)((color >> 16) & 0xff),
			(uint8_t)((color >> 8) & 0xff),
			(uint8_t)(color & 0xff));
}

/* 16.16 fixed-point source stepping, same constants as scale.c */
enum {
	G2D_SCALE_FIXED_SHIFT = 16,
	G2D_SCALE_FIXED_SCALE = 1 << G2D_SCALE_FIXED_SHIFT,
	G2D_SCALE_FIXED_MASK = G2D_SCALE_FIXED_SCALE - 1
};

/* truncating lerp of two packed argb pixels with an 8-bit weight (w0+w1=256),
   bit-identical to scale.c's scale_lerp_rb | scale_lerp_ga pair: each 16-bit
   half peaks at 255*256 = 0xFF00, so the packed channels never carry. */
static inline uint32_t g2d_scale_lerp(uint32_t a, uint32_t b, uint32_t w1) {
	uint32_t w0 = 256 - w1;
	uint32_t rb = (((a & 0x00FF00FF) * w0 + (b & 0x00FF00FF) * w1) >> 8) & 0x00FF00FF;
	uint32_t ga = (((((a >> 8) & 0x00FF00FF) * w0 + ((b >> 8) & 0x00FF00FF) * w1) >> 8)
			& 0x00FF00FF) << 8;
	return rb | ga;
}

int32_t arch_g2d_init(void) {
	return 0;
}

/* --------------------------------------------------------------- fill --- */

/* opaque solid fill of a sub-rect, clipped to the buffer bounds; the
   translucent path is arch_g2d_fill_alpha. reproduces graph_fill_cpu's
   opaque branch (graph_set_pixel of a constant) bit-for-bit. */
int32_t arch_g2d_fill(uint32_t* argb, ewokos_addr_t argb_phy, int32_t argb_w, int32_t argb_h,
		int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
	(void)argb_phy;
	if(argb == NULL || argb_w <= 0 || argb_h <= 0 || w <= 0 || h <= 0)
		return 0;
	/* defensive clip to the buffer (callers already intersect) */
	if(x < 0) { w += x; x = 0; }
	if(y < 0) { h += y; y = 0; }
	if(x + w > argb_w) w = argb_w - x;
	if(y + h > argb_h) h = argb_h - y;
	if(w <= 0 || h <= 0)
		return 0;

	uint8_t cb = (uint8_t)color;
	int same_bytes = (((color >> 8) & 0xff) == cb) &&
			(((color >> 16) & 0xff) == cb) &&
			(((color >> 24) & 0xff) == cb);
	/* whole-width rectangles are one contiguous block in memory */
	int full_rows = (x == 0 && w == argb_w);

	if(same_bytes) {
		/* all four channel bytes equal: a byte memset fills whole pixels */
		if(full_rows)
			memset(argb + (size_t)y * argb_w, cb, (size_t)w * h * 4);
		else
			for(int32_t row = 0; row < h; ++row)
				memset(argb + (size_t)(y + row) * argb_w + x, cb, (size_t)w * 4);
		return 0;
	}

	if(full_rows) {
		uint32_t* dp = argb + (size_t)y * argb_w;
		int32_t n = w * h;
		for(int32_t i = 0; i < n; ++i)
			dp[i] = color;
	}
	else {
		for(int32_t row = 0; row < h; ++row) {
			uint32_t* dp = argb + (size_t)(y + row) * argb_w + x;
			for(int32_t i = 0; i < w; ++i)
				dp[i] = color;
		}
	}
	return 0;
}

/* cpu alpha fill: blend a solid color over a sub-rect, clipped to the
   buffer bounds, exact per-pixel access with the same blend math as the
   simd paths on the other arches. alpha == 0 or an empty/fully clipped
   rect is a no-op. */
int32_t arch_g2d_fill_alpha(uint32_t* argb, int32_t argb_w, int32_t argb_h,
		int32_t x, int32_t y, int32_t w, int32_t h, uint32_t color) {
	uint8_t a;

	if(argb == NULL)
		return 0;
	a = (uint8_t)((color >> 24) & 0xff);
	if(a == 0)
		return 0;
	if(x < 0) { w += x; x = 0; }
	if(y < 0) { h += y; y = 0; }
	if(w <= 0 || h <= 0 || x >= argb_w || y >= argb_h)
		return 0;
	if(x + w > argb_w) w = argb_w - x;
	if(y + h > argb_h) h = argb_h - y;

	for(int32_t row = y; row < y + h; row++) {
		uint32_t* dp = argb + row * argb_w + x;
		for(int32_t col = 0; col < w; col++) {
			dp[col] = g2d_blend_argb_scalar(dp[col], a,
					(uint8_t)((color >> 16) & 0xff),
					(uint8_t)((color >> 8) & 0xff),
					(uint8_t)(color & 0xff));
		}
	}
	return 0;
}

/* ---------------------------------------------------------------- blt --- */

/* 1:1 copy of a sw x sh region (dw/dh ignored, mirroring the other arch
   blits which pass sr.w/sr.h for both). overlapping copies within one
   buffer stay safe with memmove ordering, exactly like graph_copy_rows. */
int32_t arch_g2d_blt(uint32_t* argb_src, ewokos_addr_t src_phy, int32_t src_w, int32_t src_h,
		int32_t sx, int32_t sy, int32_t sw, int32_t sh,
		uint32_t* argb_dst, ewokos_addr_t dst_phy, int32_t dst_w, int32_t dst_h,
		int32_t dx, int32_t dy, int32_t dw, int32_t dh) {
	(void)src_phy; (void)dst_phy; (void)dw; (void)dh;
	if(argb_src == NULL || argb_dst == NULL || sw <= 0 || sh <= 0)
		return 0;

	size_t row_bytes = (size_t)sw * sizeof(uint32_t);

	/* same buffer: memmove per row, walking backwards when the destination
	   region starts after the source so rows are not overwritten before they
	   are read (identical ordering to graph_copy_rows) */
	if(argb_src == argb_dst) {
		if(dy > sy || (dy == sy && dx > sx)) {
			for(int32_t row = sh - 1; row >= 0; --row)
				memmove(argb_dst + (size_t)(dy + row) * dst_w + dx,
						argb_src + (size_t)(sy + row) * src_w + sx, row_bytes);
		} else {
			for(int32_t row = 0; row < sh; ++row)
				memmove(argb_dst + (size_t)(dy + row) * dst_w + dx,
						argb_src + (size_t)(sy + row) * src_w + sx, row_bytes);
		}
		return 0;
	}

	for(int32_t row = 0; row < sh; ++row)
		memcpy(argb_dst + (size_t)(dy + row) * dst_w + dx,
				argb_src + (size_t)(sy + row) * src_w + sx, row_bytes);
	return 0;
}

/* alpha blit: 1:1 per-pixel source-over blend; scaled blits gather
   nearest-neighbour and blend per pixel (the g2d engine's scaled path,
   matching the other arch back ends). bit-identical to graph_blt_alpha_cpu
   for the 1:1 case. */
int32_t arch_g2d_blt_alpha(uint32_t* argb_src, ewokos_addr_t src_phy, int32_t src_w, int32_t src_h,
		int32_t sx, int32_t sy, int32_t sw, int32_t sh,
		uint32_t* argb_dst, ewokos_addr_t dst_phy, int32_t dst_w, int32_t dst_h,
		int32_t dx, int32_t dy, int32_t dw, int32_t dh, uint8_t alpha) {
	(void)src_phy; (void)dst_phy;
	if(argb_src == NULL || argb_dst == NULL ||
			src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0 ||
			sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || alpha == 0)
		return 0;

	if(!g2d_blt_clip(src_w, src_h, &sx, &sy, &sw, &sh,
			dst_w, dst_h, &dx, &dy, &dw, &dh))
		return 0;

	if(sw == dw && sh == dh) {
		for(int32_t row = 0; row < sh; row++) {
			const uint32_t* sp = argb_src + (sy + row) * src_w + sx;
			uint32_t* dp = argb_dst + (dy + row) * dst_w + dx;
			for(int32_t col = 0; col < sw; col++)
				dp[col] = g2d_blt_alpha_px(dp[col], sp[col], alpha);
		}
		return 0;
	}

	/* scaled blit: nearest-neighbour gather + scalar blend per pixel */
	for(int32_t row = 0; row < dh; row++) {
		int32_t src_y = sy + (int32_t)((int64_t)row * sh / dh);
		if(src_y >= sy + sh) src_y = sy + sh - 1;
		const uint32_t* srow = argb_src + src_y * src_w;
		uint32_t* drow = argb_dst + (dy + row) * dst_w + dx;
		for(int32_t col = 0; col < dw; col++) {
			int32_t src_x = sx + (int32_t)((int64_t)col * sw / dw);
			if(src_x >= sx + sw) src_x = sx + sw - 1;
			drow[col] = g2d_blt_alpha_px(drow[col], srow[src_x], alpha);
		}
	}
	return 0;
}

/* -------------------------------------------------------------- scale --- */

/* bilinear scale of the whole src buffer into dst with explicit per-axis
   16.16 source steps, bit-identical to graph_scale_tof_cpu (rounded 8-bit
   weights, truncating packed lerps). returns 0 on success, non-zero on
   malloc failure so the caller can fall back to the cpu reference. */
static int g2d_scale_fixed(const uint32_t* argb_src, int32_t src_w, int32_t src_h,
		uint32_t* argb_dst, int32_t dst_w, int32_t dst_h, uint32_t inv_x, uint32_t inv_y) {
	int32_t wmax = src_w - 1;
	int32_t hmax = src_h - 1;
	int32_t* x0;
	int32_t* x1;
	uint16_t* fx8;
	uint8_t* mem;
	size_t cols = (size_t)dst_w;

	if(inv_x == (uint32_t)G2D_SCALE_FIXED_SCALE && inv_y == (uint32_t)G2D_SCALE_FIXED_SCALE &&
			dst_w == src_w && dst_h == src_h) {
		memcpy(argb_dst, argb_src, (size_t)src_w * (size_t)src_h * sizeof(uint32_t));
		return 0;
	}

	/* one allocation: x0[cols] + x1[cols] + fx8 (u16, padded to 4 bytes) */
	{
		size_t fx8_bytes = (cols * sizeof(uint16_t) + 3u) & ~(size_t)3u;
		size_t total = cols * 2 * sizeof(int32_t) + fx8_bytes;
		mem = (uint8_t*)malloc(total);
		if(mem == NULL)
			return 1;
		x0 = (int32_t*)mem;
		x1 = x0 + cols;
		fx8 = (uint16_t*)((uint8_t*)x1 + cols * sizeof(int32_t));
	}

	/* column mapping + rounded 8-bit weights, computed once */
	{
		uint32_t pos = 0;
		for(int32_t j = 0; j < dst_w; j++) {
			int32_t base = (int32_t)(pos >> G2D_SCALE_FIXED_SHIFT);
			uint32_t f = pos & G2D_SCALE_FIXED_MASK;
			if(base >= wmax) { base = wmax; f = 0; }
			x0[j] = base;
			x1[j] = (base < wmax) ? base + 1 : wmax;
			fx8[j] = (uint16_t)((f + 128) >> 8);
			pos += inv_x;
		}
	}

	{
		uint32_t sy_f = 0;
		for(int32_t oy = 0; oy < dst_h; oy++) {
			int32_t y0 = (int32_t)(sy_f >> G2D_SCALE_FIXED_SHIFT);
			uint32_t fy = sy_f & G2D_SCALE_FIXED_MASK;
			uint32_t* drow = argb_dst + (size_t)oy * dst_w;
			int32_t y1;
			uint32_t fy8;

			if(y0 >= hmax) { y0 = hmax; fy = 0; }
			y1 = (y0 < hmax) ? y0 + 1 : hmax;
			fy8 = (fy + 128) >> 8;

			{
				const uint32_t* row0 = argb_src + (size_t)y0 * src_w;
				const uint32_t* row1 = argb_src + (size_t)y1 * src_w;
				for(int32_t j = 0; j < dst_w; j++) {
					uint32_t a0 = row0[x0[j]], b0 = row0[x1[j]];
					uint32_t a1 = row1[x0[j]], b1 = row1[x1[j]];
					uint32_t top = (a0 == b0) ? a0 : g2d_scale_lerp(a0, b0, fx8[j]);
					uint32_t bot = (a1 == b1) ? a1 : g2d_scale_lerp(a1, b1, fx8[j]);
					drow[j] = g2d_scale_lerp(top, bot, fy8);
				}
			}
			sy_f += inv_y;
		}
	}

	free(mem);
	return 0;
}

int32_t arch_g2d_scale_to(uint32_t* argb_src, ewokos_addr_t src_phy, int32_t src_w, int32_t src_h,
		uint32_t* argb_dst, ewokos_addr_t dst_phy, int32_t dst_w, int32_t dst_h) {
	uint32_t inv_x, inv_y;

	(void)src_phy; (void)dst_phy;
	if(argb_src == NULL || argb_dst == NULL ||
			src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
		return 0;
	if(src_w == dst_w && src_h == dst_h) {
		memcpy(argb_dst, argb_src, (size_t)src_w * (size_t)src_h * sizeof(uint32_t));
		return 0;
	}

	inv_x = (uint32_t)(((uint64_t)src_w << G2D_SCALE_FIXED_SHIFT) / (uint32_t)dst_w);
	inv_y = (uint32_t)(((uint64_t)src_h << G2D_SCALE_FIXED_SHIFT) / (uint32_t)dst_h);
	g2d_scale_fixed(argb_src, src_w, src_h, argb_dst, dst_w, dst_h, inv_x, inv_y);
	return 0;
}

/* scale with an explicit per-axis 16.16 source step, so graph_scale_tof_arch
   can pass FIXED_SCALE/scale and stay bit-exact with graph_scale_tof_cpu
   (whose step is derived from the scale factor, not the dst/src ratio).
   returns non-zero on malloc failure so the caller can use the cpu path. */
int32_t arch_g2d_scale_inv(uint32_t* argb_src, ewokos_addr_t src_phy, int32_t src_w, int32_t src_h,
		uint32_t* argb_dst, ewokos_addr_t dst_phy, int32_t dst_w, int32_t dst_h,
		uint32_t inv_x, uint32_t inv_y) {
	(void)src_phy; (void)dst_phy;
	if(argb_src == NULL || argb_dst == NULL ||
			src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
		return 0;
	return g2d_scale_fixed(argb_src, src_w, src_h, argb_dst, dst_w, dst_h, inv_x, inv_y);
}

/* ------------------------------------------------------------------ *
 * gaussian blur (in place)                                           *
 * ------------------------------------------------------------------ *
 * Bit-identical to graph_gaussian_blur_cpu, which is NOT a weighted
 * gaussian: it is a count-normalized BOX average with edge clipping
 * (out-of-bounds taps are skipped, so the divisor is the number of
 * in-bounds taps, not 2r+1), truncating integer division, the alpha
 * channel copied verbatim from the LAST in-bounds sampled pixel (never
 * averaged), and an in-place vertical pass that reads the already
 * written rows above and the still-original rows below. XWM drop
 * shadows and frosted glass rely on that alpha passthrough and box
 * response, so a true gaussian would wash them out. */

static void gaussian_blur_riscv(uint32_t* px, int W, int H, int x, int y, int w, int h, int r) {
	uint32_t* line_buffer;
	int iy;

	(void)H;
	if(px == NULL || r <= 0 || w <= 0 || h <= 0)
		return;
	/* keep the reference's line_buffer[w] indexing in bounds (the public
	   dispatcher clamps r to the pre-clip rect; re-clamp to the clipped one) */
	if(r > w) r = w;
	if(r > h) r = h;

	line_buffer = (uint32_t*)malloc((size_t)w * sizeof(uint32_t));
	if(line_buffer == NULL)
		return;

	for(iy = 0; iy < h; ++iy) {
		uint32_t* row = px + (size_t)(y + iy) * W + x;   /* row[nx] = source column */
		uint32_t* orow = row;                            /* written in place */
		int ny_hi = iy + r; if(ny_hi > h - 1) ny_hi = h - 1;
		int ny_lo = iy - r; if(ny_lo < 0) ny_lo = 0;
		int ix;

		/* ---- horizontal pass into line_buffer[0..w) ---- */
		for(ix = 0; ix < w; ++ix) {
			int lo = ix - r; if(lo < 0) lo = 0;
			int hi = ix + r; if(hi > w - 1) hi = w - 1;
			uint32_t sR = 0, sG = 0, sB = 0, alpha = 0xff;
			int nx, count = 0;
			for(nx = lo; nx <= hi; ++nx) {
				uint32_t p = row[nx];
				alpha = (p >> 24) & 0xff;
				sR += (p >> 16) & 0xff; sG += (p >> 8) & 0xff; sB += p & 0xff;
				count++;
			}
			line_buffer[ix] = (alpha << 24) | ((sR / count) << 16) | ((sG / count) << 8) | (sB / count);
		}

		/* ---- vertical pass, written back in place ---- */
		for(ix = 0; ix < w; ++ix) {
			uint32_t sR = 0, sG = 0, sB = 0, alpha = 0xff;
			int ny, count = 0;
			for(ny = ny_lo; ny <= ny_hi; ++ny) {
				uint32_t p = (ny == iy) ? line_buffer[ix] : px[(size_t)(y + ny) * W + x + ix];
				alpha = (p >> 24) & 0xff;
				sR += (p >> 16) & 0xff; sG += (p >> 8) & 0xff; sB += p & 0xff;
				count++;
			}
			orow[ix] = (alpha << 24) | ((sR / count) << 16) | ((sG / count) << 8) | (sB / count);
		}
	}

	free(line_buffer);
}

int32_t arch_g2d_gaussian(uint32_t* argb, ewokos_addr_t argb_phy, int32_t argb_w, int32_t argb_h,
		int32_t x, int32_t y, int32_t w, int32_t h, int32_t radius) {
	(void)argb_phy;
	if(argb == NULL || argb_w <= 0 || argb_h <= 0 || radius <= 0)
		return 0;
	gaussian_blur_riscv(argb, argb_w, argb_h, x, y, w, h, radius);
	return 0;
}

/* ------------------------------------------------------------------ *
 * quadrant rotation                                                  *
 * ------------------------------------------------------------------ *
 * Pure data movement matching graph_rotate_to_cpu. 90/270 walk
 * DESTINATION rows so every dst row is written left-to-right
 * (ascending); 180 is a per-row reversal. */

/* dst is (height x width); dst[y][x] = src[height-1-x][y] */
static void g2d_rotate_90_cw(const uint32_t* src, uint32_t* dst, int width, int height) {
	for(int y = 0; y < width; ++y) {
		uint32_t* d = dst + (size_t)y * height;
		for(int x = 0; x < height; ++x)
			d[x] = src[(size_t)(height - 1 - x) * width + y];
	}
}

/* dst is (height x width); dst[y][x] = src[x][width-1-y] */
static void g2d_rotate_270_cw(const uint32_t* src, uint32_t* dst, int width, int height) {
	for(int y = 0; y < width; ++y) {
		uint32_t* d = dst + (size_t)y * height;
		for(int x = 0; x < height; ++x)
			d[x] = src[(size_t)x * width + width - 1 - y];
	}
}

/* dst is (width x height); dst[y][x] = src[height-1-y][width-1-x] */
static void g2d_rotate_180(const uint32_t* src, uint32_t* dst, int width, int height) {
	for(int y = 0; y < height; ++y) {
		uint32_t* d = dst + (size_t)y * width;
		const uint32_t* s = src + (size_t)(height - 1 - y) * width;
		for(int x = 0; x < width; ++x)
			d[x] = s[width - 1 - x];
	}
}

int32_t arch_g2d_rotated_size(int32_t src_w, int32_t src_h, int32_t degree,
		int32_t* dst_w, int32_t* dst_h) {
	if(dst_w == NULL || dst_h == NULL)
		return 0;
	*dst_w = 0;
	*dst_h = 0;
	if(src_w <= 0 || src_h <= 0)
		return 0;
	degree = ((degree % 360) + 360) % 360;
	if(degree == 90 || degree == 270) {
		*dst_w = src_h;
		*dst_h = src_w;
	}
	else {
		*dst_w = src_w;
		*dst_h = src_h;
	}
	return 0;
}

int32_t arch_g2d_rotate(uint32_t* argb_src, ewokos_addr_t src_phy, int32_t src_w, int32_t src_h,
		uint32_t* argb_dst, ewokos_addr_t dst_phy, int32_t dst_w, int32_t dst_h, int32_t degree) {
	(void)src_phy; (void)dst_phy;
	if(argb_src == NULL || argb_dst == NULL ||
			src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0)
		return 0;

	degree = ((degree % 360) + 360) % 360;
	if(degree == 90 || degree == 270) {
		/* quadrant rotations that swap dimensions cannot be done in place */
		if(argb_src == argb_dst || dst_w < src_h || dst_h < src_w)
			return 0;
		if(degree == 90)
			g2d_rotate_90_cw(argb_src, argb_dst, src_w, src_h);
		else
			g2d_rotate_270_cw(argb_src, argb_dst, src_w, src_h);
		return 0;
	}
	if(degree == 180) {
		if(dst_w < src_w || dst_h < src_h)
			return 0;
		if(argb_src == argb_dst) {
			uint32_t* lo = argb_src;
			uint32_t* hi = argb_src + (size_t)src_w * src_h - 1;
			while(lo < hi) {
				uint32_t t = *lo; *lo = *hi; *hi = t;
				lo++; hi--;
			}
			return 0;
		}
		g2d_rotate_180(argb_src, argb_dst, src_w, src_h);
		return 0;
	}
	/* degree 0 or a non-quadrant angle: graph_rotate_to_cpu leaves the
	   destination untouched for these, so match that and do nothing. */
	return 0;
}

/* software scanline triangle fill: sort the three vertices by ascending Y,
   walk the two edge slopes per row, round each span exactly like the
   reference rasterizer, clip it to the caller clip window (clip_w/clip_h
   <= 0 = whole canvas) and to the buffer bounds, then fill it through the
   arch_g2d_fill / arch_g2d_fill_alpha engines above. a fully transparent
   color or a flat (zero-height) triangle is a no-op. */
int32_t arch_g2d_fill_triangle(uint32_t* argb, ewokos_addr_t argb_phy, int32_t argb_w, int32_t argb_h,
		int32_t x1, int32_t y1, int32_t x2, int32_t y2, int32_t x3, int32_t y3,
		int32_t clip_x, int32_t clip_y, int32_t clip_w, int32_t clip_h, uint32_t color) {
	int32_t x0i = x1, y0i = y1, x1i = x2, y1i = y2, x2i = x3, y2i = y3;
	int32_t xmin_c, xmax_c, ymin_c, ymax_c, ymin, ymax, opaque, y, t;
	float s01, s02, s12;

	if(argb == NULL)
		return 0;
	if(((color >> 24) & 0xff) == 0)
		return 0;

	/* sort the three vertices by ascending Y */
	if(y0i > y1i) { t = x0i; x0i = x1i; x1i = t; t = y0i; y0i = y1i; y1i = t; }
	if(y0i > y2i) { t = x0i; x0i = x2i; x2i = t; t = y0i; y0i = y2i; y2i = t; }
	if(y1i > y2i) { t = x1i; x1i = x2i; x2i = t; t = y1i; y1i = y2i; y2i = t; }

	if(y2i == y0i)
		return 0; /* degenerate (flat) */

	/* clip window: default the whole canvas */
	xmin_c = 0; ymin_c = 0; xmax_c = argb_w - 1; ymax_c = argb_h - 1;
	if(clip_w > 0 && clip_h > 0) {
		xmin_c = clip_x; ymin_c = clip_y;
		xmax_c = clip_x + clip_w - 1; ymax_c = clip_y + clip_h - 1;
		if(xmin_c < 0) xmin_c = 0;
		if(ymin_c < 0) ymin_c = 0;
		if(xmax_c > argb_w - 1) xmax_c = argb_w - 1;
		if(ymax_c > argb_h - 1) ymax_c = argb_h - 1;
	}
	if(xmin_c > xmax_c || ymin_c > ymax_c)
		return 0;

	s01 = (y1i > y0i) ? (float)(x1i - x0i) / (float)(y1i - y0i) : 0.0f;
	s02 = (float)(x2i - x0i) / (float)(y2i - y0i);
	s12 = (y2i > y1i) ? (float)(x2i - x1i) / (float)(y2i - y1i) : 0.0f;

	opaque = (((color >> 24) & 0xff) == 0xff);
	ymin = (y0i > ymin_c) ? y0i : ymin_c;
	ymax = (y2i < ymax_c) ? y2i : ymax_c;

	for(y = ymin; y <= ymax; y++) {
		float xl, xr, tt;
		int32_t xs, xe, w;

		if(y == y0i && y1i == y0i) {
			xl = (float)x1i; /* flat top: row spans v0..v1 */
		} else if(y <= y1i) {
			xl = (float)x0i + s01 * (float)(y - y0i);
		} else {
			xl = (float)x1i + s12 * (float)(y - y1i);
		}
		xr = (float)x0i + s02 * (float)(y - y0i);

		if(xl > xr) { tt = xl; xl = xr; xr = tt; }

		xs = (xl >= 0.0f) ? (int32_t)(xl + 0.5f) : (int32_t)(xl - 0.5f);
		xe = (xr >= 0.0f) ? (int32_t)(xr + 0.5f) : (int32_t)(xr - 0.5f);
		if(xs < xmin_c) xs = xmin_c;
		if(xe > xmax_c) xe = xmax_c;
		w = xe - xs + 1;
		if(w <= 0)
			continue;

		if(opaque)
			arch_g2d_fill(argb, argb_phy, argb_w, argb_h, xs, y, w, 1, color);
		else
			arch_g2d_fill_alpha(argb, argb_w, argb_h, xs, y, w, 1, color);
	}
	return 0;
}