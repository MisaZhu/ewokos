#pragma once
enum { PL_INSTALL=1, PL_UPDATE, PL_ENABLE, PL_DISABLE, PL_REMOVE, PL_IMPORT, PL_EXPORT, PL_RESTORE };
enum { PL_CLOCK=1, PL_BATTERY=2, PL_APP=4, PL_THEME=8 };
typedef struct {
    char id[24],label[16],alias[24],app[20],accent[8];
    int version,permissions,enabled,fault;
} plugin_t;
const plugin_t *plugins_get(void); /* NULL if uninstalled */
void plugins_init(void);
int plugins_action(int op); /* nonzero success */
int plugins_tick(void); /* nonzero if changed */
const char *plugins_status(void); /* English status */
int plugins_allowed(int permission); /* enabled, no fault, permission */
int plugins_assets_validate(const plugin_t *p);
void plugins_assets_set(const plugin_t *p); /* NULL clears, otherwise replacing active package */
