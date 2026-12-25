/* Run from system/basic/bin/starship with:
 * cc -I. prompt.c tests/prompt.c -o /tmp/prompt-test && /tmp/prompt-test
 */
#include "prompt.h"
#include "detect.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static star_info_t fixture;
static char out[4096];

void star_detect(star_info_t *info) {
    *info = fixture;
}

static void check(int status, int ms, int width) {
    int n = star_prompt(out,sizeof(out),status,ms,width);
    assert(n > 0 && (int)strlen(out)==n);
}

static void config(const char *s) {
    FILE *f = fopen("test.toml","w");
    assert(f && fputs(s,f)>=0 && fclose(f)==0);
}

int main(void) {
    char tmp[]="/tmp/star-prompt-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    assert(!setenv("HOME","/home/dev",1));
    assert(!setenv("STARSHIP_CONFIG","test.toml",1));
    assert(star_prompt(out,sizeof(out),0,0,80)<0);
    strcpy(fixture.cwd,"/home/dev");
    check(0,0,80);
    assert(!strcmp(out,"\033[1m\033[96m~\033[0m \r\n\033[1m\033[92m>\033[0m "));
    assert(star_prompt(out,5,0,0,80)<0 && !*out);
    assert(star_prompt(NULL,5,0,0,80)<0);
    strcpy(fixture.cwd,"/home/devel");
    check(1,0,80);
    assert(strstr(out,"/home/devel") && strstr(out,"\033[91m>"));
    strcpy(fixture.cwd,"/home/dev/src/project/tests/bin");
    strcpy(fixture.branch,"feature/a");
    strcpy(fixture.project,"demo");
    strcpy(fixture.version,"2.3.1");
    strcpy(fixture.language,"rust");
    check(0,1999,120);
    assert(strstr(out,".../project/tests/bin") && strstr(out,"git:feature/a"));
    assert(strstr(out,"demo v2.3.1") && strstr(out,"rust") && !strstr(out,"took"));
    check(0,2101,120);
    assert(strstr(out,"took 2.1s"));
    check(0,2101,10);
    assert(strstr(out,"\r\n") && strstr(out,"\033[92m>"));
    config("format = '${directory}$git_branch$line_break$character'\n"
           "[directory]\nstyle = 'bold #4bbde9' # cyan\ntruncation_length = 1\n"
           "truncation_symbol='/'\n[git_branch]\ndisabled=true\n"
           "[character]\nsuccess_symbol=\"[OK](bold green)\"\nerror_symbol='[ERR](red)'\n");
    check(0,10000,80);
    assert(!strcmp(out,"\033[1m\033[38;2;75;189;233m/bin\033[0m \r\n\033[1m\033[32mOK\033[0m "));
    check(1,10000,80);
    assert(strstr(out,"\033[31mERR") && !strstr(out,"git:"));
    config("format = '$directory$git_branch$character'\n[directory]\n"
           "truncation_length=0\nhome_symbol='HOME'\n[git_branch]\nsymbol='on '\n");
    strcpy(fixture.cwd,"/home/dev/实验");
    strcpy(fixture.branch,"\033]0;no\a\n\xc2\x9b\x80\xf0");
    check(0,0,80);
    assert(strstr(out,"HOME/实验") && strstr(out,"on ?]0;no") && !strstr(out,"\033]"));
    assert(!strchr(out,'\n') && !strchr(out,'\a') && !strchr(out,'\x9b'));
    config("format = '$cmd_duration$character'\n[cmd_duration]\nmin_time=200\n");
    check(0,300,80);
    assert(strstr(out,"took 300ms"));
    assert(!unlink("test.toml") && !mkfifo("test.toml",0600));
    check(0,0,80);
    assert(strstr(out,"\033[96m~/实验"));
    assert(!unlink("test.toml"));
    assert(!chdir("/") && !rmdir(tmp));
    puts("PASS Starship rendering, config, width, untrusted text and FIFO");
}
