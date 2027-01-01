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
#include "shell.h"

bool _script_mode = false;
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
    //if cmd file is fullpath.
    if(cmd[0] == '/') {
        strcpy(fname, cmd);
        if(vfs_get_by_name(fname, &info) == 0 &&
                FS_IS_TYPE(info.type, FS_TYPE_FILE)) {
            cmd[at] = c;
            strcpy(full_cmd, cmd);
            return 0;
        }
    }
    else if(cmd[0] == '.' && cmd[1] == '/') { //current path
        char cwd[FS_FULL_NAME_MAX+1];
        const char* path = getcwd(cwd, FS_FULL_NAME_MAX);
        snprintf(fname, FS_FULL_NAME_MAX-1, "%s/%s", path, cmd+2);
        if(vfs_get_by_name(fname, &info) == 0 &&
                FS_IS_TYPE(info.type, FS_TYPE_FILE)) {
            cmd[at] = c;
            snprintf(full_cmd, FS_FULL_NAME_MAX-1, "%s/%s", path, cmd+2);
            return 0;
        }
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

static bool is_all_digits(const char* s) {
    if(*s == 0)
        return false;
    while(*s != 0) {
        if(*s < '0' || *s > '9')
            return false;
        s++;
    }
    return true;
}

/* One bash-style VAR=val prefix assignment; value is malloc'd. */
typedef struct {
    char name[64];
    char* value;
} assign_t;

/* Parse leading NAME=value prefix tokens (bash-style). Values may be
 * double quoted so VAR="a b" keeps its space; the quotes are stripped.
 * *rest is left at the first token that is not an assignment. */
static int parse_assigns(char* cmd, assign_t* assigns, int max, char** rest) {
    int n = 0;
    char* s = cmd;
    while(n < max) {
        while(*s == ' ' || *s == '\t')
            s++;
        char* p = s;
        if(!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || *p == '_'))
            break;
        while((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                (*p >= '0' && *p <= '9') || *p == '_')
            p++;
        if(*p != '=')
            break;

        int nl = (int)(p - s);
        if(nl > (int)sizeof(assigns[n].name)-1)
            nl = (int)sizeof(assigns[n].name)-1;
        memcpy(assigns[n].name, s, (size_t)nl);
        assigns[n].name[nl] = 0;

        /* value: up to unquoted whitespace or a shell operator */
        p++;
        char* v = p;
        bool inQ = false;
        while(*p != 0) {
            if(*p == '"')
                inQ = !inQ;
            else if(!inQ && (*p == ' ' || *p == '\t' ||
                        *p == '|' || *p == '>' || *p == '<'))
                break;
            p++;
        }
        char* value = (char*)malloc((size_t)(p - v) + 1);
        if(value == NULL)
            break;
        int out = 0;
        for(char* q = v; q < p; q++) {
            if(*q != '"')
                value[out++] = *q;
        }
        value[out] = 0;
        assigns[n].value = value;
        n++;
        s = p;
    }
    while(*s == ' ' || *s == '\t')
        s++;
    *rest = s;
    return n;
}

/* Read one redirection target token from s: either a "double quoted"
 * string or a bare word ending at unquoted whitespace or a shell operator.
 * Returns the position right after the token. */
static char* read_redir_token(char* s, char* out, int outsz) {
    while(*s == ' ' || *s == '\t')
        s++;
    int n = 0;
    if(*s == '"') {
        s++;
        while(*s != 0 && *s != '"') {
            if(n < outsz-1)
                out[n++] = *s;
            s++;
        }
        if(*s == '"')
            s++;
    }
    else {
        while(*s != 0 && *s != ' ' && *s != '\t' &&
                *s != '>' && *s != '<' && *s != '|' && *s != ';') {
            if(n < outsz-1)
                out[n++] = *s;
            s++;
        }
    }
    out[n] = 0;
    return s;
}

/* Open fname relative to cwd and dup it onto target_fd. */
static int open_redir_file(const char* fname, int target_fd, int flags) {
    char full_name[FS_FULL_NAME_MAX] = { 0 };
    char cwd[FS_FULL_NAME_MAX] = { 0 };
    if(fname[0] != '/')
        snprintf(full_name, FS_FULL_NAME_MAX-1, "%s/%s",
                getcwd(cwd, FS_FULL_NAME_MAX-1), fname);
    else
        strncpy(full_name, fname, FS_FULL_NAME_MAX-1);
    int32_t fd = open(full_name, flags, 0666);
    if(fd < 0)
        return -1;
    if(fd != target_fd) {
        int32_t r = dup2(fd, target_fd);
        close(fd);
        if(r < 0)
            return -1;
    }
    return 0;
}

/* Apply every redirection in s in order, left to right: `<`, `>`, `>>`,
 * `>&N`/`N>&M` and optional fd prefixes such as `2>`.  Runs in the child
 * before exec, so the fd overrides survive into the executed command. */
static void apply_redirs(char* s) {
    while(*s != 0) {
        while(*s == ' ' || *s == '\t')
            s++;
        if(*s == 0)
            break;

        int fd = -1;
        if(*s >= '0' && *s <= '9') {
            char* d = s;
            while(*d >= '0' && *d <= '9')
                d++;
            if(*d != '>' && *d != '<') { /* stray word, not a redirection */
                while(*s != 0 && *s != ' ' && *s != '\t')
                    s++;
                continue;
            }
            char num[16];
            int nl = (int)(d - s);
            if(nl > (int)sizeof(num)-1)
                nl = (int)sizeof(num)-1;
            memcpy(num, s, (size_t)nl);
            num[nl] = 0;
            fd = atoi(num);
            s = d;
        }

        char op = *s++;
        if(op == '>') {
            if(*s == '>') { /* append */
                s++;
                if(fd < 0)
                    fd = 1;
                char name[FS_FULL_NAME_MAX] = { 0 };
                s = read_redir_token(s, name, sizeof(name));
                if(name[0] == 0 ||
                        open_redir_file(name, fd, O_WRONLY | O_CREAT | O_APPEND) != 0) {
                    printf("error: '%s' open failed!\n", name);
                    exit(-1);
                }
            }
            else if(*s == '&') { /* fd duplication: >&N / N>&M */
                s++;
                char tok[32] = { 0 };
                s = read_redir_token(s, tok, sizeof(tok));
                if(fd < 0)
                    fd = 1;
                if(tok[0] == '-') {
                    close(fd);
                }
                else if(is_all_digits(tok)) {
                    int src = atoi(tok);
                    if(dup2(src, fd) < 0) {
                        printf("error: dup2(%d, %d) failed!\n", src, fd);
                        exit(-1);
                    }
                }
                else if(tok[0] != 0 &&
                        open_redir_file(tok, fd, O_WRONLY | O_CREAT | O_TRUNC) != 0) {
                    printf("error: '%s' open failed!\n", tok);
                    exit(-1);
                }
            }
            else {
                if(fd < 0)
                    fd = 1;
                char name[FS_FULL_NAME_MAX] = { 0 };
                s = read_redir_token(s, name, sizeof(name));
                if(name[0] == 0 ||
                        open_redir_file(name, fd, O_WRONLY | O_CREAT | O_TRUNC) != 0) {
                    printf("error: '%s' open failed!\n", name);
                    exit(-1);
                }
            }
        }
        else if(op == '<') {
            if(fd < 0)
                fd = 0;
            char name[FS_FULL_NAME_MAX] = { 0 };
            s = read_redir_token(s, name, sizeof(name));
            if(name[0] == 0 ||
                    open_redir_file(name, fd, O_RDONLY) != 0) {
                printf("error: '%s' open failed!\n", name);
                exit(-1);
            }
        }
    }
}

static int do_cmd(char* cmd) {
    while(*cmd == ' ')
        cmd++;
    char fname[FS_FULL_NAME_MAX];
    char full_cmd[FS_FULL_NAME_MAX];
    if(find_exec(cmd, fname, full_cmd) != 0) {
        printf("'%s' not found!\n", cmd);
        return -1;
    }

    if(access(fname, X_OK) != 0) {
        printf("'%s' inexecutable!\n", fname);
        return -1;
    }

    if(proc_exec(full_cmd) != 0) {
        printf("'%s' exec failed: %s\n", fname, strerror(errno));
        return -1;
    }
    return 0;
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
    bool inQ = false;
    char* p = cmd;
    while(*p == ' ' || *p == '\t')
        p++;

    /* VAR=val prefix: apply here, in the command's own process, so the
     * values reach the exec'd image via saveenv() without touching the
     * shell's environment. Per stage, so `A=1 x | y` scopes A to x. */
    assign_t assigns[8];
    char* rest = p;
    int na = parse_assigns(p, assigns, 8, &rest);
    for(int i = 0; i < na; i++) {
        setenv(assigns[i].name, assigns[i].value);
        free(assigns[i].value);
    }
    p = rest;

    /* Find the first unquoted redirection operator: everything before it is
     * the command, everything from there on is redirection syntax. */
    char* redir_at = NULL;
    char* scan = p;
    while(*scan != 0) {
        char c = *scan;
        if(c == '"')
            inQ = !inQ;
        else if(!inQ && (c == '>' || c == '<')) {
            redir_at = scan;
            break;
        }
        scan++;
    }
    if(redir_at == NULL)
        return (*p == 0) ? 0 : do_cmd(p);

    /* A run of digits glued directly in front of the operator is an fd
     * prefix (`2>err`, `0<input`) only when it forms its own token. */
    char* fd_start = redir_at;
    while(fd_start > p && fd_start[-1] >= '0' && fd_start[-1] <= '9')
        fd_start--;
    bool has_fd = (fd_start < redir_at) &&
        (fd_start == p || fd_start[-1] == ' ' || fd_start[-1] == '\t');
    char* redir_src = has_fd ? fd_start : redir_at;
    char* cmd_end = redir_src;
    while(cmd_end > p && (cmd_end[-1] == ' ' || cmd_end[-1] == '\t'))
        cmd_end--;

    char redirs[FS_FULL_NAME_MAX];
    int rlen = (int)strlen(redir_src);
    if(rlen > FS_FULL_NAME_MAX-1)
        rlen = FS_FULL_NAME_MAX-1;
    memcpy(redirs, redir_src, (size_t)rlen);
    redirs[rlen] = 0;

    char saved = *cmd_end;
    *cmd_end = 0;
    apply_redirs(redirs);
    int res = 0;
    if(p[0] != 0)
        res = do_cmd(p);
    *cmd_end = saved;
    return res;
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

    for(int i = 0; i < stage_num; i++) {
        ewok_waitpid(pids[i]);
    }
    return 0;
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
static void exec_segment(char* cmd) {
    while(*cmd == ' ' || *cmd == '\t')
        cmd++;
    if(cmd[0] == 0)
        return;
    if(cmd[0] == '#') /* comment: skip to end of segment */
        return;

    if(cmd[0] == '@')
        cmd++;
    else if(_script_mode)
        printf("%s\n", cmd);

    /* bash-style VAR=val prefix assignments. With no command word the
     * values persist in this shell; otherwise they belong to the command
     * alone: builtins get them applied/restored around the call, external
     * commands keep the prefix in the text so do_stage_cmd() applies it
     * inside the forked child. */
    assign_t assigns[8];
    char* rest = cmd;
    int na = parse_assigns(cmd, assigns, 8, &rest);
    if(na > 0 && *rest == 0) {
        for(int i = 0; i < na; i++) {
            setenv(assigns[i].name, assigns[i].value);
            free(assigns[i].value);
        }
        return;
    }

    if(na > 0) {
        char* saved[8];
        for(int i = 0; i < na; i++) {
            const char* old = getenv(assigns[i].name);
            saved[i] = (old != NULL) ? strdup(old) : NULL;
            setenv(assigns[i].name, assigns[i].value);
        }
        int res = handle_shell_cmd(rest);
        for(int i = 0; i < na; i++) {
            if(saved[i] != NULL) {
                setenv(assigns[i].name, saved[i]);
                free(saved[i]);
            }
            else {
                unsetenv(assigns[i].name);
            }
            free(assigns[i].value);
        }
        if(res == 0 || _terminated)
            return;
        /* not a builtin: fall through with the prefix still in cmd */
    }
    else if(handle_shell_cmd(cmd) == 0) {
        return;
    }
    if(_terminated) /* builtin (exit) may have set this */
        return;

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
    }
    else if(fg != 0) {
        ewok_waitpid(child_pid);
    }
    else {
        /* background: make sure the child has detached before we go on
         * (and possibly exit), or the kernel kills it with us. */
        wait_child_detached(child_pid);
    }
}

/* Not static: cmd_gets reprints the prompt after listing TAB candidates. */
void prompt(void) {
    int uid = getuid();
    const char* cid = getenv("CONSOLE_ID");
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

    int fd_in = 0;
    if(!has_c && argind < argc) {
        fd_in = open(argv[argind], O_RDONLY);
        if(fd_in < 0)
            return -1;
        _script_mode = true;
    }

    setenv("PATH", "/sbin:/bin:/bin/x");

    const char* home = getenv("HOME");
    if(home == NULL || home[0] == 0)
        home = "/";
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
        if(gets_res != 0 && cmdstr->len == 0)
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
