#include <assert.h>
#include "../shell/navigation.h"

int main(void) {
    char cwd[512];
    assert(getcwd(cwd,sizeof(cwd)));
    assert(!setenv("HOME",cwd,1));
    assert(!mkdir("omarchy",0700));
    jump_to("~/omarchy",1);
    jump_to("..",1);
    jump_to("oma",1);
    assert(is_directory("../omarchy"));
    jump_to("~",1);
    assert(!mkdir("oma",0700));
    jump_to("oma",1);
    char path[512];
    assert(getcwd(path,sizeof(path)));
    assert(!strcmp(strrchr(path,'/'),"/oma"));
    char clipped[512];
    assert(clip_text(clipped,"a中b",2) == 1 && !strcmp(clipped,"a"));
    assert(clip_text(clipped,"a中b",3) == 4 && !strcmp(clipped,"a中"));
    assert(clip_text(clipped,"aé中",2) == 3 && !strcmp(clipped,"aé"));
    assert(clip_text(clipped,"a\033[2J",8) == 5 && !strcmp(clipped,"a [2J"));
    char date[11];
    assert(try_date(date,NULL,0) && !strcmp(date,"undated"));
    assert(!valid_try_date("1900-02-29"));
    assert(valid_try_date("2000-02-29"));
    assert(!valid_try_date("2024-04-31"));
    assert(!valid_try_date("2024-13-01"));
    assert(!valid_try_date("2024-1-01"));
    assert(!valid_try_date("2024-01-00"));
    assert(!valid_try_date("2024/01/01"));
    assert(!valid_try_date("2024-01-01/"));
    assert(!setenv("TRY_DATE","2025-02-29",1));
    try_project("invalid-date",1);
    assert(getcwd(cwd,sizeof(cwd)) && !strcmp(path,cwd));
    assert(!setenv("TRY_DATE","2024-02-29",1));
    try_project("probe",1);
    assert(getcwd(path,sizeof(path)));
    assert(strstr(path,"/Work/tries/2024-02-29-probe"));
    try_project("../invalid",1);
    assert(getcwd(cwd,sizeof(cwd)) && !strcmp(path,cwd));
    choice_t commands[] = {{"hello",0,0},{"help",0,1},{"ls",0,2}};
    assert(rank_choices(commands,3,"HL") == 2);
    assert(!strcmp(commands[0].text,"hello"));
    assert(rank_choices(commands,3,"lp") == 1);
    assert(!strcmp(commands[0].text,"help"));
    assert(rank_choices(commands,3,"unmatched") == 0);
    return 0;
}
