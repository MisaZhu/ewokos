#pragma once
#include <ewwl.h>
#include <font/font.h>
#include <ewoksys/klog.h>
#include <ewoksys/kernel_tic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { INK=0xff192f4c, MUTED=0xff526985, WHITE=0xffffffff, BLUE=0xff245fb5,
       TEAL=0xff087e76, PLATE=0xffe3ebf6, BG=0xfff3f6fb, LIMIT=512 };
extern int width,height,dirty,editing;
extern char field[LIMIT],status[112];
extern graph_t *canvas;
void edit(int enabled);
void label(int x,int y,const char *s,int size,uint32_t color);
void button(int x,int y,int w,const char *s,uint32_t bg);
void entry(int x,int y,int w,const char *placeholder,int secret);
typedef struct {
    const char *name,*title;
    void (*start)(const char *path);
    void (*paint)(void);
    void (*tap)(int x,int y);
    void (*submit)(void);
    void (*scroll)(int by);
    int (*tick)(uint64_t now);
    void (*finish)(void);
} page_t;
extern const page_t browser,network,media;
