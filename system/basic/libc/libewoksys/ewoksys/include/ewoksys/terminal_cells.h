#ifndef EWOKSYS_TERMINAL_CELLS_H
#define EWOKSYS_TERMINAL_CELLS_H

#include <stdint.h>

/* Display policy shared by the graphical PTY and its line editor. The grid
 * supports one combining mark, not general grapheme or emoji shaping. */
static inline int terminal_cell_width(uint32_t u) {
    if((u>=0x300 && u<=0x36f) || (u>=0x1ab0 && u<=0x1aff) ||
       (u>=0x20d0 && u<=0x20ff) || (u>=0xfe00 && u<=0xfe0f) ||
       u==0x200d || u==0xfeff || u==0x200b) return 0;
    if((u>=0x1100 && u<=0x115f) || u==0x2329 || u==0x232a ||
       (u>=0x2e80 && u<=0xa4cf && u!=0x303f) ||
       (u>=0xac00 && u<=0xd7a3) || (u>=0xf900 && u<=0xfaff) ||
       (u>=0xfe10 && u<=0xfe19) || (u>=0xfe30 && u<=0xfe6f) ||
       (u>=0xff01 && u<=0xff60) || (u>=0xffe0 && u<=0xffe6) ||
       (u>=0x1f300 && u<=0x1faff) || (u>=0x20000 && u<=0x3fffd)) return 2;
    return 1;
}
#endif
