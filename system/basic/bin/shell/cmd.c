#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/errno.h>
#include <stdio.h>
#include <ewoksys/vfs.h>
#include <ewoksys/core.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>

#include <ewoksys/mstr.h>
#include <fcntl.h>
#include <ewoksys/klog.h>
#include <ewoksys/syscall.h>
#include <setenv.h>
#include "shell.h"

#include "navigation.h"

static int write_all_retry(int fd, const void* buf, size_t len) {
    const char* p = (const char*)buf;
    size_t off = 0;
    while(off < len) {
        ssize_t wr = write(fd, p + off, len - off);
        if(wr > 0) {
            off += (size_t)wr;
            continue;
        }
        if(errno == EAGAIN || errno == EINTR) {
            usleep(1000);
            continue;
        }
        if(wr == 0 && errno == 0)
            errno = EPIPE;
        return -1;
    }
    return 0;
}

static void export_all(void) {
    char buf[256] = {0};
    char ** env;
    extern char ** environ;
    str_t* out = str_new("");
    env = environ;
    for (env; *env; ++env) {
        memset(buf, 0, sizeof(buf));
        char* key = buf;
        char* value = buf;
        for(int i= 0;i < sizeof(buf)-1; i++){
            char c = (*env)[i];
            if(c == '\0'){
                break;
            }
            else if(c == '='){
                buf[i] = '\0';
                value = &buf[i+1];
            }else{
                buf[i] = c;
            }
        }
        if(key[0] != 0){
            if(out != NULL) {
                str_add(out, "declare -x ");
                str_add(out, key);
                str_addc(out, '=');
                str_add(out, value);
                str_addc(out, '\n');
            }
            else {
                printf("declare -x %s=%s\n", key, value);
            }
        }
  }
    if(out != NULL) {
        if(out->len > 0)
            write_all_retry(1, out->cstr, out->len);
        str_free(out);
    }
}

static void export_get(const char* arg) {
    const char* value = getenv(arg);
    if(value == NULL)
        value = "";
    printf("%s=%s\n", arg, value);
}

static int export_set(const char* arg) {
    char name[64] = {0};
    char* v = strchr(arg, '=');
    if(v == NULL)
        return 1;
    int len = v-arg;
    strncpy(name, arg, len < 64 ? len : 63);

    len = strlen(name)-1;
    while(len >= 0) {
        if(name[len] == ' ' || name[len] == '\t') {
            name[len] = 0;
            len--;
        }
        else
            break;
    }

    v++;
    while(*v == ' ' || *v == '\t')
        v++;

    return setenv(name, v) != 0;
}

static int export(const char* arg) {
    char* v = strchr(arg, '=');
    if(v == NULL)
        export_get(arg);
    else
        return export_set(arg);
    return 0;
}

static int history(void) {
    old_cmd_t* oc = _history_tail;
    while(oc != NULL) {
        printf("%s\n", oc->cmd->cstr);
        oc = oc->prev;
    }
    return 0;
}

static int set_stdio(const char* dev) {
    if(!_script_mode)
        return -1;

    while(*dev == ' ' || *dev == '\t') /*skip all space*/
        dev++;

    int fd = open(dev, O_RDWR);
    if(fd > 0) {
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        dup2(fd, VFS_BACKUP_FD0);
        close(VFS_BACKUP_FD1);
        close(fd);
        setenv("CONSOLE_ID", dev);
        return 0;
    }
    return -1;
}

int32_t handle_shell_cmd(const char* cmd) {
    if(strcmp(cmd, "exit") == 0) {
        _terminated = true;
        return 0;
    }
    else if(!strcmp(cmd, "cd") || !strncmp(cmd, "cd ", 3)) {
        return jump_to(cmd+2, !_script_mode);
    }
    else if(!strcmp(cmd, "try") || !strncmp(cmd, "try ", 4)) {
        return try_project(cmd+3, !_script_mode);
    }
    else if(strcmp(cmd, "export") == 0) {
        export_all();
        return 0;
    }
    else if(strncmp(cmd, "export ", 7) == 0) {
        return export(cmd+7);
    }
    else if(strcmp(cmd, "history") == 0) {
        return history();
    }
    else if(strncmp(cmd, "set_stdio ", 10) == 0) {
        return set_stdio(cmd+10) != 0;
    }

    return -1; /*not shell internal command*/
}
