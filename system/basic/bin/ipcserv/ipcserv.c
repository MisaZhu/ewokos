#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <ewoksys/mstr.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc.h>
#include <unistd.h>
#include <sys/stat.h>

/*
 * A driver that stays alive but never reaches ipc_ready() used to freeze the
 * whole init.rd line here: shell runs ipcserv synchronously, so every later
 * service (wland, netd, sshd, ...) was never started and the board went
 * silent on the network while a splash message stayed on screen. Wait with a
 * cap and kill the stuck child so the profile can move on (the retry loop
 * below still re-attempts it).
 */
#define IPCSERV_READY_BUDGET_US (20 * 1000 * 1000)
/* displayd's DCP/USB-PD bring-up can exceed the default budget when no
 * monitor is attached (it waits for HPD before falling back to the firmware
 * framebuffer); allow it to finish the fallback instead of being killed. */
#define IPCSERV_DISPLAY_READY_BUDGET_US (45 * 1000 * 1000)

static uint32_t ready_budget_us(const char* cmd) {
    if(cmd != NULL && strstr(cmd, "displayd") != NULL)
        return IPCSERV_DISPLAY_READY_BUDGET_US;
    return IPCSERV_READY_BUDGET_US;
}

static int run(const char* cmd) {
    int pid = fork();
    if(pid == 0) {
        proc_detach();

        if(proc_exec(cmd) != 0) {
            fprintf(stderr, "ipcserv: exec %s failed errno=%d\n", cmd, errno);
            exit(-1);
        }
    }
    else {
        uint32_t budget = ready_budget_us(cmd);
        int r = ipc_wait_ready_timeout(pid, budget);
        if(r == -2) {
            fprintf(stderr, "ipcserv: %s not ready after %dms, killing pid %d\n",
                    cmd, budget / 1000, pid);
            kill(pid, SIGKILL);
            return -2;   /* stuck alive: retrying would only stall boot again */
        }
        if(r != 0)
            return -1;
    }
    return 0;
}

/* Boot-time launches intermittently lose the child before it reaches
 * ready (transient ipc setup refusal / early exit under boot load); a
 * manual relaunch of the same binary always survives. Give the service a
 * bounded second chance instead of leaving it dead for the whole session:
 * every attempt is logged so a retry that heals the boot is visible in the
 * boot log, and a genuinely broken service still reports ERR after the
 * cap instead of looping forever. */
#define IPCSERV_TRIES 3

static int run_retry(const char* cmd) {
    for(int i = 0; i < IPCSERV_TRIES; i++) {
        int r = run(cmd);
        if(r == 0)
            return 0;
        if(r == -2)
            return -1;
        fprintf(stderr, "ipcserv: %s died before ready (try %d/%d)\n",
                cmd, i + 1, IPCSERV_TRIES);
        if(i + 1 < IPCSERV_TRIES)
            usleep(200000);
    }
    return -1;
}

int main(int argc, char* argv[]) {

    struct stat buf;
    if(argc< 2)
        return -1;

    if(strncmp(argv[1], "/drivers", 8) == 0)
        //printf("\033[1mdev: %-42s \033[0m", argv[1]);
        printf("\033[1mdev: %s \033[0m", argv[1]);
    else
        //printf("run: %-42s ", argv[1]);
        printf("run: %s ", argv[1]);
    int ret = stat(argv[1], &buf);
    /* X_OK only tests the others-execute bit (0001).  Images built on
     * Windows (mke2fs -d) come out 0770, which has no others-execute bit,
     * so a naive `st_mode & X_OK` test silently rejects every driver.  Test
     * any execute bit instead. */
    if(ret >= 0 && (buf.st_mode & (S_IXUSR|S_IXGRP|S_IXOTH))){
        str_t* cmd = str_new("");
        for(int i=1; i<argc; i++) {
            str_add(cmd, argv[i]);
            str_addc(cmd, ' ');
        }

        ret = run_retry(cmd->cstr);
        str_free(cmd);
        if(ret == 0)
            printf("[\033[32m%s\033[0m]\n", "OK"); //green for ok
        else
            printf("[\033[31m%s\033[0m]\n", "ERR!"); //red for failed
    }
    else 
        printf("[\033[31m%s\033[0m]\n", "Missed!"); //red for failed
    return ret;
}
