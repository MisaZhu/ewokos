#ifndef EWWAYD_SERVICES_H
#define EWWAYD_SERVICES_H
#include "desktop-api.h"

enum { SERVICE_NOTICES=8 };
typedef struct {
    char time[6],title[32],body[64];
} service_notice_t;

/* Empty strings and negative readings indicate unavailable data. A panel
 * with a writable control but no driver-reported level has brightness=-1
 * and brightness_control=1. All percentages are integer values. */
typedef struct {
    char clock[6],date[16],network[32];
    int battery,charging,volume,brightness,brightness_control;
    unsigned count,unread;
    service_notice_t notices[SERVICE_NOTICES];
} service_state_t;

const service_state_t *services_get(void);
void services_init(const char *exe);
int services_worker(int argc,char **argv);
int services_tick(void);
void services_child_close(void);
void services_finish(void);

/* Asynchronous. Only driver readback changes the displayed level. */
int services_save(unsigned value);
/* Internal worker snapshot only. The public desktop protocol continues
 * to expose space_prefs_t and never transfers per-output divider state. */
enum { SPACE_OUTPUTS=8, SPACE_CUTS=32 };
typedef struct {
    char version[4];
    space_prefs_t prefs;
    unsigned short nested[SPACE_COUNT][SPACE_OUTPUTS][SPACE_CUTS];
} space_record_t;
extern space_record_t shell_layout;
int services_save_spaces(const space_record_t *value);
int services_set_volume(int percent);
int services_set_brightness(int percent);
void services_notify(const char *title,const char *body);
void services_read(void);
void services_clear(void);

#endif
