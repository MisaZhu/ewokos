#pragma once
/* Only the local, trusted tools menu may start capture. */
void capture_begin(int mode);
void capture_cancel(void);
int capture_active(void);
void capture_pointer(int x,int y,int down);
void capture_key(int code);
void capture_tick(void);
