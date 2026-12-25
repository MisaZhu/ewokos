/* One detached EwokOS server per session. Core owns the name -> pid/uuid
 * mapping, so a crashed server never leaves a stale file or device behind. */
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#include "mux.h"

#define SERVER "/bin/tmux --serve "
enum { CLIENTS = 8, FRAME = 256*1024, CHUNK = 4096, INPUT = 256, QUEUE = 32 };
enum { INFO = 0x544d00, ATTACH, UPDATE, MORE, LEAVE, DETACH, STOP };
enum { OK, GONE, BUSY, ERROR, EXITED };

typedef struct {
    uint32_t server, client, version;
    int rows, cols, offset;
} request_t;

typedef struct {
    int status, count, size;
    uint32_t version;
} reply_t;

typedef struct {
    int pid, rows, cols;
    uint32_t uuid;
    /* Pin a multi-packet frame until this client requests the next one.
     * A slow client cannot hold up publication to any other client. */
    char *snapshot;
    int size;
    uint32_t version;
} client_t;

typedef struct {
    client_t *client;
    uint32_t uuid;
    int len;
    char data[INPUT];
} event_t;

static struct {
    client_t clients[CLIENTS];
    event_t queue[QUEUE];
    int pending, size, stopping;
    uint32_t version;
    char *frame;
} srv;
static int owner;
static uint32_t self;

static int valid_name(const char *s) {
    if (!s || !*s || strlen(s) > 32) return 0;
    for (; *s; ++s) {
        if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
            (*s >= '0' && *s <= '9') || *s == '-' || *s == '_') continue;
        return 0;
    }
    return 1;
}

static void service(char id[64], const char *name) {
    snprintf(id, 64, "tmux.%d.%s", owner, name);
}

static void remove_client(client_t *c) {
    if (c && c->uuid) {
        c->uuid = 0;
        klog("TMUX_DETACH\n");
    }
}

/* Single-task IPC only handles bounded copies and state changes. Shell
 * startup, terminal processing and all PTY I/O run on the normal stack. */
static void handle(int pid, int cmd, proto_t *in, proto_t *out, void *arg) {
    (void)arg;
    request_t r;
    procinfo_t peer;
    reply_t reply = {.status = ERROR};
    const char *data = NULL;
    int n = 0;
    client_t *c = NULL, *slot = NULL;

    if (proto_read_to(in, &r, sizeof r) != sizeof r || r.server != self ||
        !r.client || proc_info(pid, &peer) || peer.uid != owner ||
        peer.uuid != r.client || peer.state == ZOMBIE) goto done;
    if (srv.stopping) {
        reply.status = EXITED;
        goto done;
    }
    for (int i = 0; i < CLIENTS; ++i) {
        client_t *p = &srv.clients[i];
        if (!p->uuid) slot = p;
        else {
            ++reply.count;
            if (p->pid == pid && p->uuid == r.client) c = p;
        }
    }

    reply.status = OK;
    switch (cmd) {
    case INFO: break;
    case STOP: srv.stopping = 1; break;
    case DETACH:
        for (int i = 0; i < CLIENTS; ++i) remove_client(&srv.clients[i]);
        break;
    case LEAVE: remove_client(c); break;
    case ATTACH:
    case UPDATE: {
        int len;
        void *keys = proto_read(in, &len);
        if (r.rows <= 0 || r.cols <= 0 || len < 0 || len > INPUT ||
            (len && !keys)) goto invalid;
        if (!c && cmd == ATTACH) {
            if (!slot) goto invalid;
            c = slot;
            c->pid = pid;
            c->uuid = r.client;
            klog("TMUX_ATTACH\n");
        }
        if (!c) {
            reply.status = GONE;
            break;
        }
        c->rows = r.rows;
        c->cols = r.cols;
        if (len) {
            if (srv.pending == QUEUE) {
                reply.status = BUSY;
                break;
            }
            event_t *e = &srv.queue[srv.pending++];
            e->client = c;
            e->uuid = c->uuid;
            e->len = len;
            memcpy(e->data, keys, len);
        }
        if (r.version != srv.version) {
            reply.version = c->version = srv.version;
            reply.size = c->size = srv.size;
            n = srv.size;
            if (n > CHUNK) {
                memcpy(c->snapshot, srv.frame, n);
                n = CHUNK;
            }
            data = srv.frame;
        }
        break;
    }
    case MORE:
        if (!c || c->version != r.version || c->size <= CHUNK ||
            r.offset < CHUNK || r.offset >= c->size) goto invalid;
        reply.size = c->size;
        reply.version = c->version;
        n = c->size - r.offset;
        if (n > CHUNK) n = CHUNK;
        data = c->snapshot + r.offset;
        break;
    default:
    invalid:
        reply.status = ERROR;
        break;
    }
done:
    PF->add(out, &reply, sizeof reply);
    if (n > 0) PF->add(out, data, n);
}

static int serve(const char *name) {
    char id[64], env[96];
    service(id, name);
    proc_detach();
    int fd = open("/dev/null", O_RDWR);
    if (fd < 0) return 1;
    for (int i = 0; i < 3; ++i)
        if (i != fd && dup2(fd, i) < 0) return 1;
    for (int i = 3; i < MAX_OPEN_FILE_PER_PROC; ++i) close(i);
    snprintf(env, sizeof env, "%s,%d,0", id, getpid());
    setenv("TMUX", env);

    srv.frame = malloc(FRAME);
    if (!srv.frame) return 1;
    for (int i = 0; i < CLIENTS; ++i) {
        srv.clients[i].snapshot = malloc(FRAME);
        if (!srv.clients[i].snapshot) return 1;
    }
    int rows = 24, cols = 80;
    if (mx_init(name, rows, cols)) return 1;
    if (ipc_serv_run(handle, NULL, NULL, IPC_NON_BLOCK) || ipc_serv_reg(id)) {
        mx_destroy();
        return 1;
    }
    klog("TMUX_READY\n");
    int dirty = 1;
    while (ipc_disable() == 0) {
        if (srv.stopping) break;
        int h = 0, w = 0;
        for (int i = 0; i < CLIENTS; ++i) {
            client_t *c = &srv.clients[i];
            if (!c->uuid) continue;
            if (!proc_check_uuid(c->pid, c->uuid)) {
                remove_client(c);
                continue;
            }
            if (!h || c->rows < h) h = c->rows;
            if (!w || c->cols < w) w = c->cols;
        }
        if (h && (rows != h || cols != w) && !mx_resize(h, w)) {
            rows = h;
            cols = w;
            dirty = 1;
        }
        for (int i = 0; i < srv.pending; ++i) {
            event_t *e = &srv.queue[i];
            if (e->uuid != e->client->uuid) continue;
            if (mx_input(e->data, e->len) == 1) remove_client(e->client);
            dirty = 1;
        }
        srv.pending = 0;
        int tick = mx_tick();
        if (tick < 0) break;
        if (dirty || tick) {
            srv.size = mx_render(srv.frame, FRAME);
            if (srv.size < 0 || srv.size > FRAME) break;
            ++srv.version;
            dirty = 0;
        }
        ipc_enable();
        usleep(h ? 10000 : 40000);
    }
    srv.stopping = 1;
    ipc_enable();
    ipc_serv_unreg(id);
    mx_destroy();
    klog("TMUX_STOP\n");
    return 0;
}

typedef struct {
    int pid;
    uint32_t uuid;
    char name[33];
} session_t;

static int lookup(const char *name, session_t *s) {
    char id[64];
    service(id, name);
    int pid = ipc_serv_get(id);
    procinfo_t p;
    if (pid < 0 || proc_info(pid, &p) || p.uid != owner || !p.uuid ||
        p.state == ZOMBIE || strncmp(p.cmd, SERVER, sizeof SERVER - 1) ||
        strcmp(p.cmd + sizeof SERVER - 1, name)) return -1;
    s->pid = pid;
    s->uuid = p.uuid;
    strcpy(s->name, name);
    return 0;
}

/* A complete frame is assembled before touching the terminal, including
 * across disconnection, resize and background output from other panes. */
static int request(session_t *s, int cmd, request_t *r, char *keys, int len,
                   char *frame, reply_t *result) {
    r->client = self;
    r->server = s->uuid;
    r->offset = 0;
    for (;;) {
        if (!proc_check_uuid(s->pid, s->uuid)) return -1;
        proto_t in, out;
        PF->init(&in)->add(&in, r, sizeof *r);
        if (len) PF->add(&in, keys, len);
        PF->init(&out);
        int rc = ipc_call_bounded(s->pid, cmd, &in, &out, 3000000);
        PF->clear(&in);
        reply_t a;
        if (rc || proto_read_to(&out, &a, sizeof a) != sizeof a ||
            a.status == ERROR || a.size < 0 || a.size > FRAME) {
            PF->clear(&out);
            return -1;
        }
        if (a.status != OK || !a.size) {
            PF->clear(&out);
            *result = a;
            return a.status;
        }
        int n;
        void *chunk = proto_read(&out, &n);
        if (!frame || !chunk || n <= 0 || n > CHUNK || n > a.size - r->offset ||
            (r->offset && (a.version != r->version || a.size != result->size))) {
            PF->clear(&out);
            return -1;
        }
        memcpy(frame + r->offset, chunk, n);
        PF->clear(&out);
        *result = a;
        r->version = a.version;
        r->offset += n;
        if (r->offset == a.size) return OK;
        cmd = MORE;
        len = 0;
    }
}

static int control(session_t *s, int cmd) {
    request_t r = {0};
    reply_t a;
    return request(s, cmd, &r, NULL, 0, NULL, &a) == OK ? a.count : -1;
}

static int output(const char *p, int n) {
    int retries = 0;
    while (n > 0) {
        int k = write(1, p, n > CHUNK ? CHUNK : n);
        if (k > 0) {
            p += k;
            n -= k;
            retries = 0;
        } else if (k < 0 && (errno == EINTR || errno == EAGAIN) && ++retries < 2000)
            usleep(1000);
        else return -1;
    }
    return 0;
}

static int attach(session_t *s) {
    static const char enter[] = "\033[?1049h";
    static const char leave[] = "\033[?1049l\033[0m\033[?25h";
    struct termios saved, raw;
    if (tcgetattr(0, &saved)) return 1;
    raw = saved;
    cfmakeraw(&raw);
    char *frame = malloc(FRAME);
    if (!frame || tcsetattr(0, TCSANOW, &raw)) {
        free(frame);
        return 1;
    }

    int cmd = ATTACH, len = 0, ticks = 0, rc = -1;
    request_t r = {.rows = 24, .cols = 80};
    reply_t a;
    char keys[INPUT];
    if (output(enter, sizeof enter - 1)) goto restore;
    for (;;) {
        if (ticks++ % 8 == 0) {
            struct winsize ws;
            if (!ioctl(0, TIOCGWINSZ, &ws) && ws.ws_row && ws.ws_col) {
                r.rows = ws.ws_row;
                r.cols = ws.ws_col;
            }
        }
        rc = request(s, cmd, &r, keys, len, frame, &a);
        if (rc == BUSY) {
            usleep(10000);
            continue;
        }
        if (rc != OK || output(frame, a.size)) break;
        cmd = UPDATE;
        len = 0;
        struct pollfd f = {.fd = 0, .events = POLLIN};
        int ready = poll(&f, 1, 20);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0 || (f.revents & (POLLHUP | POLLERR | POLLNVAL))) break;
        if (ready && (f.revents & POLLIN)) {
            len = read(0, keys, sizeof keys);
            if (len < 0 && (errno == EAGAIN || errno == EINTR)) len = 0;
            else if (len <= 0) break;
        }
    }
restore:
    output(leave, sizeof leave - 1);
    tcsetattr(0, TCSANOW, &saved);
    free(frame);
    if (rc == GONE) printf("[detached (from session %s)]\n", s->name);
    else if (rc == EXITED || (cmd == UPDATE && !proc_check_uuid(s->pid, s->uuid))) puts("[exited]");
    else {
        control(s, LEAVE);
        return 1;
    }
    return 0;
}

static int start(const char *name, session_t *s) {
    int pid = fork();
    if (pid < 0) return -1;
    if (!pid) {
        char cmd[96];
        snprintf(cmd, sizeof cmd, SERVER "%s", name);
        proc_exec(cmd);
        _exit(1);
    }
    /* exec replaces the fork child UUID. Capture the final identity only
     * once core has accepted registration from the new image. */
    for (int i = 0; i < 500 && proc_get_uuid(pid); ++i) {
        if (!lookup(name, s)) return s->pid == pid ? 0 : -1;
        usleep(10000);
    }
    return -1;
}

/* Look up every candidate in core as well: children can temporarily
 * inherit the daemon command line between fork and exec. */
static int scan(int cmd, session_t *selected) {
    int n = syscall0(SYS_GET_PROCS_NUM) + 8;
    procinfo_t *procs = calloc(n, sizeof *procs);
    if (!procs) return -1;
    n = syscall2(SYS_GET_PROCS, n, (ewokos_addr_t)procs);
    int found = 0;
    for (int i = 0; i < n; ++i) {
        procinfo_t *p = &procs[i];
        const char *name = p->cmd + sizeof SERVER - 1;
        session_t s;
        if (p->uid != owner || p->type != TASK_TYPE_PROC ||
            strncmp(p->cmd, SERVER, sizeof SERVER - 1) || !valid_name(name) ||
            lookup(name, &s) || s.pid != p->pid || s.uuid != p->uuid) continue;
        int count = control(&s, cmd == STOP ? STOP : INFO);
        if (count < 0) continue;
        if (cmd == INFO)
            printf("%s: %d clients%s\n", name, count, count ? " (attached)" : "");
        *selected = s;
        ++found;
    }
    free(procs);
    return found ? 0 : -1;
}

static int fail(const char *msg) {
    fprintf(stderr, "tmux: %s\n", msg);
    return 1;
}

static int usage(void) {
    puts("tmux [new-session|new [-d] [-s name]]\n"
         "tmux attach-session|attach|a [-t name]\n"
         "tmux list-sessions|ls|kill-server\n"
         "tmux has-session|kill-session|detach-client [-t name]\n"
         "Ctrl-b then ? for keys, d to detach.");
    return 0;
}

int main(int argc, char **argv) {
    owner = getuid();
    self = proc_get_uuid(getpid());
    const char *cmd = argc > 1 ? argv[1] : "new";
    const char *name = NULL;
    int op, detached = 0;
    session_t s;
#define IS(x) (!strcmp(cmd, x))
    if (IS("--serve") && argc == 3 && valid_name(argv[2])) return serve(argv[2]);
    if (IS("-V") || IS("--version")) {
        puts("tmux (EwokOS compatible) 1.0");
        return 0;
    }
    if (IS("help") || IS("-h") || IS("--help")) return usage();
    if (IS("ls") || IS("list-sessions") || IS("kill-server")) {
        if (argc != 2) return fail("unexpected argument");
        return scan(IS("kill-server") ? STOP : INFO, &s) ? fail("no sessions") : 0;
    }
    if (IS("new") || IS("new-session")) op = 0;
    else if (IS("attach-session") || IS("attach") || IS("a")) op = ATTACH;
    else if (IS("has-session") || IS("has")) op = INFO;
    else if (IS("kill-session")) op = STOP;
    else if (IS("detach-client") || IS("detach")) op = DETACH;
    else return fail("unknown command (see tmux help)");
#undef IS
    for (int i = 2; i < argc; ++i) {
        if (!op && !strcmp(argv[i], "-d")) detached = 1;
        else if (!strcmp(argv[i], op ? "-t" : "-s") && ++i < argc) name = argv[i];
        else return fail("invalid arguments (see tmux help)");
    }
    if (name && !valid_name(name)) return fail("use 1-32 letters, digits, '-' or '_'");
    const char *nested = getenv("TMUX");
    char current[33];
    if (op && !name && nested && !strncmp(nested, "tmux.", 5)) {
        const char *start = strchr(nested + 5, '.');
        const char *end = start ? strchr(++start, ',') : NULL;
        if (end && end - start <= 32) {
            memcpy(current, start, end - start);
            current[end - start] = 0;
            if (valid_name(current)) name = current;
        }
    }
    if ((!op || op == ATTACH) && !detached) {
        struct termios tty;
        if (nested && *nested) return fail("already inside tmux");
        if (tcgetattr(0, &tty)) return fail("a terminal is required");
    }
    if (!op) {
        char number[16];
        if (!name) {
            for (int i = 0; i < 10000; ++i) {
                snprintf(number, sizeof number, "%d", i);
                if (lookup(number, &s)) break;
            }
            name = number;
        }
        if (!lookup(name, &s)) return fail("duplicate session");
        if (start(name, &s)) return fail("server failed to start");
        if (detached) return 0;
    } else {
        if (name ? lookup(name, &s) : scan(ATTACH, &s))
            return op == INFO ? 1 : fail("session not found");
        if (op != ATTACH) return control(&s, op) < 0;
    }
    return attach(&s) ? fail("terminal or server disconnected") : 0;
}
