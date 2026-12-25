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
    try_project("probe",1);
    assert(getcwd(path,sizeof(path)));
    assert(strstr(path,"/Work/tries/") && strstr(path,"-probe"));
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
