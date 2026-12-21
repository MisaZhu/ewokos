#pragma once
#include <stdint.h>

enum { FPS_NONE, FPS_COMPOSE, FPS_GLASS, FPS_OVERVIEW, FPS_ZOOM, FPS_MINIMIZE, FPS_SLIDE, FPS_MOVE, FPS_COUNT };
uint64_t x_now_us(void);
void x_fps_commit(unsigned kind, unsigned step, unsigned animation, uint64_t start,
                  uint64_t submit, uint64_t end, int result);
char* x_fps_report(const char* detail);
enum { PH_POLL, PH_FULL, PH_DESKTOP, PH_FRAME, PH_BACKDROP, PH_FROST, PH_MASK,
       PH_CLIENT, PH_BLEND, PH_ANIM, PH_INFO, PH_REPAINT, PH_SNAPSHOT, PH_REBUILD, PH_RELEASE, PH_ACQUIRE, PH_COUNT };
void x_phase(unsigned phase, uint64_t start);
char* x_phase_report(void);
