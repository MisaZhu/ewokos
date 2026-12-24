#pragma once
#include "../ewwayd/theme.h"
void p16_theme(const ew_theme_t *value,int reduced);
#define P13_STAGE "/home/misa/wlp13/"
#define P13_TRIAL P13_STAGE "res/p11/"
#define P12_STAGE "/home/misa/wlp12/"
#define P12_TRIAL P12_STAGE "res/p11/"
#define P11_RES "/apps/nsh/res/p11/"
#define P11_STAGE "/home/misa/wlp11/"
#define P11_TRIAL P11_STAGE "res/p11/"
typedef struct {
    const char *key,*title,*id;
    int w,h;
} p11_app_t;
extern const p11_app_t *p11;
void p11_theme(int dark);
void p11_metrics(const char *event);
