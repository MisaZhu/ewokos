#pragma once

/* A registered alias only identifies an existing public launcher target.
 * Its label is display data, never a command or path. */
int plugin_alias_target(void);
const char *plugin_alias_name(void);
int plugin_theme_toggle(void);
int plugin_theme_active(void);
