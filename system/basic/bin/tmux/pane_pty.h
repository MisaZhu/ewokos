#pragma once

#ifdef __cplusplus
extern "C" {
#endif

enum { PANE_SLOTS = 16, PANE_READ_SIZE = 8192, PANE_WRITE_MAX = 2047 };
int pane_open(int slot, int rows, int cols);
int pane_resize(int slot, int rows, int cols);
int pane_write(int slot, const char *bytes, int len);
/* Supply at least PANE_READ_SIZE bytes. Returns 0 while idle, -1 on hangup. */
int pane_read(int slot, char *buf, int cap);
void pane_close(int slot);

#ifdef __cplusplus
}
#endif
