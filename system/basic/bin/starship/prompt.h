#pragma once

/* Returns a complete, nul-terminated prompt's byte count, or -1 for fallback. */
int star_prompt(char *out, int cap, int status, unsigned long duration_ms, int cols);
