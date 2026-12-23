/* Optional EwokOS guest probe. The host replay supplies a deterministic
 * process table and uses the same checks without running fork(). */
#ifndef WAIT_HOST
#include <sys/wait.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#endif

static int absent(int pid) {
    int status = 99;
    errno = 0;
    int result = waitpid(pid, &status, WNOHANG);
    int err = errno;
    int fixed = result == -1 && err == ECHILD && status == 99;
    int known = !err && (pid == -1 ? result == 0 && status == 99 :
                                      result == pid && status == 0);
    printf("%s waitpid(%d,WNOHANG) result=%d status=%d errno=%d expected=-1/99/%d\n",
           fixed ? "XPASS" : known ? "XFAIL" : "FAIL", pid, result, status, err, ECHILD);
    return !known;
}

int main(void) {
    int changed = absent(-1);
#ifdef WAIT_HOST
    int pid = 23;
#else
    int pid = fork();
    if (pid == 0) exit(73);
    if (pid < 0) return 2;
    int status = 99, result = 0;
    for (int i = 0; i < 3000 && !result; ++i) {
        result = waitpid(pid, &status, WNOHANG);
        if (!result) usleep(1000);
    }
    if (result != pid || !WIFEXITED(status) || WEXITSTATUS(status) != 73) {
        printf("FAIL waitprobe fixture pid=%d result=%d status=%d\n", pid, result, status);
        return 2;
    }
#endif
    changed += absent(pid);
    return changed ? 1 : 77;
}
