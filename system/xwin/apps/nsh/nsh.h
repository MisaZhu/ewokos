#ifndef NSH_EWOKOS_H
#define NSH_EWOKOS_H

/* Called synchronously by Rust during nsh_render. Coordinates are workspace
 * pixels. Text is NUL-terminated UTF-8, anchored at its top center. */
void nsh_rect(int x, int y, int w, int h, int radius, unsigned argb);
void nsh_text(int x, int y, int size, unsigned argb, const char *text);

/* Rust entry points. Input returns nonzero when another frame is needed. */
void nsh_render(int w, int h);
int nsh_press(int x, int y);
int nsh_key(int key);

#endif
