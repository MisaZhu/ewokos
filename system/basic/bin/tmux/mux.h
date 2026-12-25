#pragma once

#ifdef __cplusplus
extern "C" {
#endif

int mx_init(const char *name, int rows, int cols);
int mx_resize(int rows, int cols);
int mx_input(const char *data, int len);
int mx_tick(void);
int mx_render(char *buf, int cap);
void mx_destroy(void);

#ifdef __cplusplus
}
#endif
