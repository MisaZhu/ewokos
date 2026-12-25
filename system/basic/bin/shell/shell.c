#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <ewoksys/vfs.h>
#include <ewoksys/core.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>

#include <ewoksys/mstr.h>
#include <fcntl.h>
#include <ewoksys/syscall.h>
#include <ewoksys/wait.h>
#include <ewoksys/keydef.h>
#include <sys/errno.h>
#include <setenv.h>
#include <sys/ioctl.h>
#include <time.h>
#include "shell.h"
#include "../starship/prompt.h"

bool _script_mode = false;
bool _graphical_pty = false;
bool _terminated = false;

old_cmd_t* _history = NULL;
old_cmd_t* _history_tail = NULL;


#define ENV_PATH "PATH"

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
            /* park on the node's WR wait queue with a bounded deadline
             * instead of probing the write once per ms: the driver's wake
             * edge releases us early, an idle retry costs zero CPU. */
            vfs_block_by_fd_timeout(fd, VFS_EVT_WR, 100*1000);
            continue;
        }
        if(wr == 0 && errno == 0)
            errno = EPIPE;
        return -1;
    }
    return 0;
}

static int32_t find_exec(char* cmd, char* fname, char* full_cmd) {
    fname[0] = 0;
    fsinfo_t info;
    //get the cmd file name(without arguments).
    int32_t i = 0;	
    int32_t at = -1;
    char c = 0;
    while(cmd[i] != 0) {
        if(cmd[i] == ' ') {
            c = ' ';
            cmd[i] = 0;
            break;
        }
        i++;
    }
    at = i;
    /* Explicit paths never fall back to PATH. In particular, bin/task is
       project-local without implicitly trusting a project's bin directory. */
    if(strchr(cmd, '/')) {
        char *resolved = realpath(cmd, NULL);
        cmd[at] = c;
        if(!resolved || strlen(resolved) + strlen(cmd+at) >= FS_FULL_NAME_MAX ||
                vfs_get_by_name(resolved, &info) || !FS_IS_TYPE(info.type, FS_TYPE_FILE)) {
            free(resolved);
            return -1;
        }
        strcpy(fname, resolved);
        snprintf(full_cmd, FS_FULL_NAME_MAX, "%s%s", resolved, cmd+at);
        free(resolved);
        return 0;
    }
    //search executable file in PATH dirs.
    const char* paths = getenv(ENV_PATH);
    if(paths == NULL)
        paths = "";
    char path[FS_FULL_NAME_MAX] = {0};
    i = 0;
    while(1) {
        if(paths[i] == 0 || paths[i] == ':') {
            strncpy(path, paths, i);
            path[i] = 0;
            if(path[0] != 0) {
                snprintf(fname, FS_FULL_NAME_MAX-1, "%s/%s", path, cmd);
                if(vfs_get_by_name(fname, &info) == 0 &&
                        FS_IS_TYPE(info.type, FS_TYPE_FILE)) {
                    cmd[at] = c;
                    snprintf(full_cmd, FS_FULL_NAME_MAX-1, "%s/%s", path, cmd);
                    return 0;
                }
            }
            if(paths[i] == 0)
                break;
            paths = paths+i+1;
            i = 0;
            fname[0] = 0;
        }
        ++i;
    }
    cmd[at] = c;
    return -1;
}

static void redir(const char* fname, int in) {
    while(*fname == ' ')
        fname++;

    char full_name[FS_FULL_NAME_MAX] = { 0 };
    char cwd[FS_FULL_NAME_MAX] = { 0 };
    if(fname[0] != '/')
        snprintf(full_name, FS_FULL_NAME_MAX-1, "%s/%s", 
                getcwd(cwd, FS_FULL_NAME_MAX-1),
                fname);
    else
        strncpy(full_name, fname, FS_FULL_NAME_MAX-1);

    if(in != 0) {
        int32_t fd = open(full_name, O_RDONLY);
        if(fd < 0) {
            printf("error: '%s' open failed!\n", fname);
            exit(-1);
        }
        dup2(fd, 0);
        close(fd);
    }
    else {

        int32_t fd = open(full_name, O_WRONLY | O_CREAT | O_TRUNC, 0666);
        if(fd < 0) {
            printf("error: '%s' open failed!\n", fname);
            exit(-1);
        }
        dup2(fd, 1);
        close(fd);
    }
}

static int do_cmd(char* cmd) {
    while(*cmd == ' ')
        cmd++;
    char fname[FS_FULL_NAME_MAX];
    char full_cmd[FS_FULL_NAME_MAX];
    if(find_exec(cmd, fname, full_cmd) != 0) {
        printf("'%s' not found!\n", cmd);
        return 127;
    }

    if(access(fname, X_OK) != 0) {
        printf("'%s' inexecutable!\n", fname);
        return 126;
    }

    proc_exec(full_cmd);
    return 126; /* successful exec never returns */
}

static void close_exec_fds(void) {
    for(int fd = 3; fd < MAX_OPEN_FILE_PER_PROC; fd++) {
        if(fd == VFS_BACKUP_FD0)
            continue;
        close(fd);
    }
}

static char* find_unquoted_pipe(char* cmd) {
    bool inQ = false;
    while(*cmd != 0) {
        if(*cmd == '"')
            inQ = !inQ;
        else if(!inQ && *cmd == '|')
            return cmd;
        cmd++;
    }
    return NULL;
}

/* Locate the next unquoted ';' command separator (bash-style). A ';'
 * inside double quotes is treated as a literal character. Returns NULL
 * when no separator remains. */
static char* find_unquoted_semicolon(char* cmd) {
    bool inQ = false;
    while(*cmd != 0) {
        if(*cmd == '"')
            inQ = !inQ;
        else if(!inQ && *cmd == ';')
            return cmd;
        cmd++;
    }
    return NULL;
}

static int do_stage_cmd(char* cmd) {
    char* proc = NULL;
    bool inQ = false;
    while(*cmd != 0) {
        char c = *cmd++;
        if(c == '"')
            inQ = !inQ;

        if(!inQ && proc == NULL && c == ' ')
            continue;

        if(!inQ && c == '>') {
            *(cmd-1) = 0;
            redir(cmd, 0);
            return do_cmd(proc);
        }
        else if(!inQ && c == '<') {
            *(cmd-1) = 0;
            redir(cmd, 1);
            return do_cmd(proc);
        }
        else if(proc == NULL) {
            proc = cmd-1;
        }
    }

    if(proc != NULL)
        return do_cmd(proc);
    return 0;
}

static int run_cmd(char* cmd);
static int do_pipe_cmd(char* cmd) {
    char* stages[32];
    int pids[32];
    int stage_num = 0;
    int prev_read = -1;
    char* stage = cmd;

    while(stage != NULL && stage_num < 32) {
        char* sep = find_unquoted_pipe(stage);
        if(sep != NULL) {
            *sep = 0;
            stages[stage_num++] = stage;
            stage = sep + 1;
            continue;
        }
        stages[stage_num++] = stage;
        break;
    }

    if(stage_num <= 1)
        return do_stage_cmd(cmd);

    for(int i = 0; i < stage_num; i++) {
        int fds[2] = {-1, -1};
        bool last = (i == stage_num - 1);
        if(!last && pipe(fds) != 0) {
            if(prev_read >= 0)
                close(prev_read);
            printf("pipe create failed!\n");
            return -1;
        }

        int pid = fork();
        if(pid < 0) {
            if(prev_read >= 0)
                close(prev_read);
            if(fds[0] >= 0)
                close(fds[0]);
            if(fds[1] >= 0)
                close(fds[1]);
            printf("fork failed! errno=%d\n", errno);
            return -1;
        }

        if(pid == 0) {
            if(prev_read >= 0) {
                dup2(prev_read, 0);
            }
            if(!last) {
                dup2(fds[1], 1);
            }
            if(prev_read >= 0)
                close(prev_read);
            if(fds[0] >= 0)
                close(fds[0]);
            if(fds[1] >= 0)
                close(fds[1]);
            close_exec_fds();
            exit(do_stage_cmd(stages[i]));
        }

        pids[i] = pid;
        if(prev_read >= 0)
            close(prev_read);
        if(!last) {
            close(fds[1]);
            prev_read = fds[0];
        }
        else {
            prev_read = -1;
        }
    }

    if(prev_read >= 0)
        close(prev_read);

    int status = 0;
    for(int i = 0; i < stage_num; i++)
        status = ewok_waitpid(pids[i]);
    return status; /* pipeline status is the last stage */
}

static int run_cmd(char* cmd) {
    if(find_unquoted_pipe(cmd) != NULL)
        return do_pipe_cmd(cmd);
    return do_stage_cmd(cmd);
}

/* Execute one ';'-separated segment: handles the optional '@' no-echo
 * prefix, shell builtins, a trailing '&' for background, then forks and
 * waits (or lets the child detach). Mirrors the previous top-level body
 * of main() so each segment behaves like a standalone command line. */
static void wait_child_detached(int32_t pid); /* fwd: defined below */
static int run_segment(char* cmd) {
    if(cmd[0] == '@')
        cmd++;
    else if(_script_mode)
        printf("%s\n", cmd);

    int builtin = handle_shell_cmd(cmd);
    if(builtin >= 0)
        return builtin;

    int len = (int)strlen(cmd)-1;
    int fg = 1;
    if(len >= 0 && cmd[len] == '&') {
        cmd[len] = 0;
        fg = 0;
    }

    int child_pid = fork();
    if(child_pid == 0) {
        if(fg == 0)
            proc_detach();
        close_exec_fds();
        int res = run_cmd(cmd);
        exit(res);
    }
    else if(child_pid < 0) {
        printf("fork failed! errno=%d\n", errno);
        return 1;
    }
    else if(fg != 0) {
        return ewok_waitpid(child_pid);
    }
    else {
        /* background: make sure the child has detached before we go on
         * (and possibly exit), or the kernel kills it with us. */
        wait_child_detached(child_pid);
        return 0;
    }
}

static int last_status;
static unsigned long duration_ms;

static unsigned long monotonic_ms(void) {
    struct timespec now;
    if(clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return 0;
    return (unsigned long)now.tv_sec * 1000UL + now.tv_nsec / 1000000;
}

static void exec_segment(char* cmd) {
    while(*cmd == ' ' || *cmd == '\t')
        cmd++;
    if(!*cmd || *cmd == '#')
        return;
    unsigned long start = _graphical_pty ? monotonic_ms() : 0;
    last_status = run_segment(cmd);
    if(_graphical_pty) {
        unsigned long end = monotonic_ms();
        duration_ms = start && end ? end - start : 0;
    }
}

/* Keep CONSOLE_ID as the device path for applications. Only show a short
 * pane number in graphical tmux prompts, including TAB redraws. */
static const char* tmux_pane_id(void) {
    if(!_graphical_pty || !getenv("TMUX"))
        return NULL;
    const char* id = getenv("TMUX_PANE");
    if(!id || id[0] != '%' || !id[1])
        return NULL;
    for(int i = 1; id[i]; ++i)
        if(i > 2 || id[i] < '0' || id[i] > '9')
            return NULL;
    return id;
}

/* Not static: cmd_gets reprints the prompt after listing TAB candidates. */
void prompt(void) {
    if(_graphical_pty) {
        const char *enabled = getenv("EW_STARSHIP");
        if(!enabled || strcmp(enabled, "0")) {
            static char rendered[4096];
            struct winsize ws = {0};
            ioctl(0, TIOCGWINSZ, &ws);
            int n = star_prompt(rendered, sizeof(rendered), last_status,
                                duration_ms, ws.ws_col ? ws.ws_col : 80);
            if(n > 0 && n <= (int)sizeof(rendered)) {
                write_all_retry(1, rendered, n);
                return;
            }
        }
    }
    int uid = getuid();
    const char* cid = tmux_pane_id();
    if(cid == NULL)
        cid = getenv("CONSOLE_ID");
    const char* user = getenv("USER");
    if(cid == NULL || cid[0] == 0)
        cid = "unknown";
    char cwd[FS_FULL_NAME_MAX+1];
    char out[FS_FULL_NAME_MAX+64];
    const char* mark = (uid == 0) ? "#" : "$";
    const char* path = getcwd(cwd, FS_FULL_NAME_MAX);
    int len;
    if(path == NULL)
        path = "/";

    if(user != NULL && user[0] != 0)
        len = snprintf(out, sizeof(out), "\033[4m[%s:%s]:%s%s\033[0m ", cid, user, path, mark);
    else
        len = snprintf(out, sizeof(out), "\033[4m[%s]:%s%s\033[0m ", cid, path, mark);
    if(len > 0) {
        if((size_t)len >= sizeof(out))
            len = (int)sizeof(out) - 1;
        write_all_retry(1, out, (size_t)len);
    }
}

/*
 * A background child calls proc_detach() (father_pid=0) as its first act, but
 * fork() parks it in BLOCK until cored clones it, so this shell can reach
 * exit() first. proc_terminate() then SIG_STOPs every task still carrying
 * father_pid==<this shell>, killing the child before it ever execs - the
 * intermittent "/bin/x/xlauncher did not start" boot failure (xlauncher is the
 * last `cmd &` in xinit.rd, so it has the smallest window). Block until the
 * child has actually detached (or is gone) so a trailing background command
 * always survives this shell's exit.
 */
static void wait_child_detached(int32_t pid) {
    if(pid <= 0)
        return;
    procinfo_t info;
    uint32_t waited = 0;
    while(waited < 2000000) { /* 2s ceiling: detach normally lands in a few ms */
        if(proc_info(pid, &info) != 0 || info.uuid == 0)
            return;         /* child gone / slot freed */
        if(info.father_pid == 0)
            return;         /* detached: it now survives our exit */
        usleep(1000);
        waited += 1000;
    }
}

static int doargs(int argc, char* argv[]) {
    int c = 0;
    while (c != -1) {
        c = getopt (argc, argv, "i");
        if(c == -1)
            break;

        switch (c) {
        case '?':
            return -1;
        default:
            c = -1;
            break;
        }
    }
    return optind;
}

int main(int argc, char* argv[]) {
    _script_mode = false;
    _history = NULL;
    _terminated = 0;
    setbuf(stdout, NULL);
    setbuf(stderr, NULL);

    /* -c ['<command>']: run one command line (bash-style, ';' separators
     * and pipes included) then exit. Used by sshd for one-shot exec
     * requests. With no argument the line comes from EWOK_SHELL_CMD, so
     * sshd can hand it over without argv splitting/quoting concerns. */
    const char* oneshot = NULL;
    bool has_c = false;
    for(int i = 1; i < argc; i++) {
        if(strcmp(argv[i], "-c") == 0) {
            has_c = true;
            oneshot = (i+1 < argc) ? argv[i+1] : getenv("EWOK_SHELL_CMD");
            if(oneshot == NULL)
                oneshot = "";
            break;
        }
    }

    int argind = has_c ? argc : doargs(argc, argv);

    /* A closed graphical PTY is not an Enter key. Consume the opt-in
     * here so it never changes the behaviour of scripts or child shells. */
    bool discard_partial = getenv("EW_PTY_DISCARD_PARTIAL") != NULL;
    if(discard_partial)
        unsetenv("EW_PTY_DISCARD_PARTIAL");
    int fd_in = 0;
    if(!has_c && argind < argc) {
        fd_in = open(argv[argind], O_RDONLY);
        if(fd_in < 0)
            return -1;
        _script_mode = true;
    }

    _graphical_pty = discard_partial && !_script_mode && !has_c;
    setenv("PATH", "/sbin:/bin:/bin/x");

    const char* home = getenv("HOME");
    if(home == NULL || home[0] == 0)
        home = "/";
    /* New tmux panes inherit the server's working directory. */
    if(!tmux_pane_id())
        chdir(home);
    str_t* cmdstr = str_new("");
    if(oneshot != NULL) {
        /* same segment loop as the interactive path, over the -c string */
        char* cmd = (char*)oneshot;
        add_history(cmd);
        char* seg = cmd;
        while(_terminated == 0) {
            char* sep = find_unquoted_semicolon(seg);
            if(sep != NULL) {
                *sep = 0;
                exec_segment(seg);
                seg = sep + 1;
                continue;
            }
            exec_segment(seg);
            break;
        }
        free_history();
        return 0;
    }
    while(_terminated == 0) {
        if(fd_in == 0) {
            prompt();
        }

        int gets_res = cmd_gets(fd_in, cmdstr);
        if(gets_res != 0 && (cmdstr->len == 0 || _graphical_pty))
            break;

        char* cmd = cmdstr->cstr;
        if(cmd[0] == 0)
            continue;

        if(cmd[0] == '#')
            continue;

        add_history(cmdstr->cstr);

        /* Split on unquoted ';' and run each segment in order (bash-style).
         * Segments are terminated in place by writing '\0' over the ';', so
         * the buffer is safe to hand to exec_segment() as a C string. Stops
         * early once a segment sets _terminated (e.g. `exit`). */
        char* seg = cmd;
        while(_terminated == 0) {
            char* sep = find_unquoted_semicolon(seg);
            if(sep != NULL) {
                *sep = 0;
                exec_segment(seg);
                seg = sep + 1;
                continue;
            }
            exec_segment(seg);
            break;
        }
    }
    if(fd_in > 0) //close initrd file
        close(fd_in);
    free_history();
    return 0;
}
