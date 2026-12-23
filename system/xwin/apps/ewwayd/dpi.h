#pragma once
/* Physical compositor canvas with ceil-rounded logical boundaries. The
 * weak declaration keeps standalone host fixtures and legacy builds 1:1. */
enum { DPI_QUERY=0x102 };
#ifdef EW_DPI_IMPL
int ew_dpi_profile;
#define EW_DPI_STATE ew_dpi_profile
#else
extern int ew_dpi_profile __attribute__((weak));
#define EW_DPI_STATE (&ew_dpi_profile ? ew_dpi_profile:0)
#endif
/* Four decimal digits: density index, text index, touch and large buttons. */
static inline int dpi_valid(int code) {
    return code>=1000 && code<4000 && code/100%10<=4 &&
           code/10%10<=1 && code%10<=1;
}
static inline int dpi_active(void) { return EW_DPI_STATE!=0; }
static inline int dpi_scale(void) { return dpi_active() ? 50+50*(EW_DPI_STATE/1000):100; }
static inline int dpi_font(void) { return dpi_active() ? 90+10*(EW_DPI_STATE/100%10):100; }
static inline int dpi_touch(void) { return EW_DPI_STATE/10%10; }
static inline int dpi_large(void) { return EW_DPI_STATE%10; }
static inline int dp(int x) {
    return (int)(((long long)x*dpi_scale()+(x>0 ? 99:0))/100);
}
static inline int sp(int x) {
    return (int)(((long long)x*dpi_scale()*dpi_font()+5000)/10000);
}
static inline int ui_logical(int x) {
    int s=dpi_scale();
    return (int)(((long long)x*100-(x<0 ? s-1:0))/s);
}
static inline int touch_dp(int x) { return dpi_touch() ? dp(x):x; }
