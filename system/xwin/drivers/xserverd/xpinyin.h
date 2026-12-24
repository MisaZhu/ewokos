#pragma once
#include "xserver.h"

bool pinyin_key(x_t* x, xevent_t* ev);
void pinyin_cancel(x_t* x);
void pinyin_draw(x_t* x, graph_t* g);
