#ifndef EW_STARSHIP_DETECT_H
#define EW_STARSHIP_DETECT_H

typedef struct {
    char cwd[512], branch[128], project[64], version[64], language[32];
} star_info_t;

/* Missing or unreadable data is represented by empty strings. */
void star_detect(star_info_t *info);

#endif
