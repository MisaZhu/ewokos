#ifndef EWWAYD_SCALE_H
#define EWWAYD_SCALE_H

/* displayd handles scanout rotation. These dimensions describe its packed
 * canvas before rotation. Logical intervals are half-open. For a logical
 * coordinate i, ceil(i*s/100) is the first physical sample for that cell. */
static inline int logical_extent(int pixels,int scale) {
    return (pixels-1)*100/scale+1;
}

static inline int logical_pixel(int x,int scale) {
    return x*100/scale;
}

static inline int pixel_boundary(int x,int scale,int limit) {
    int v=(x*scale+99)/100;
    return v>limit ? limit:v;
}

static inline int bound_pixel(int x,int limit) {
    return x<0 ? 0:x>=limit ? limit-1:x;
}

static inline void unrotate_pixel(int *x,int *y,int w,int h,int rotation) {
    int a=*x,b=*y;
    switch(rotation) {
    case 1: *x=b; *y=h-1-a; break;
    case 2: *x=w-1-a; *y=h-1-b; break;
    case 3: *x=w-1-b; *y=a; break;
    }
    *x=bound_pixel(*x,w);
    *y=bound_pixel(*y,h);
}
#endif
