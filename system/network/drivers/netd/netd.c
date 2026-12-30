#include <stdlib.h>
#include <stdbool.h>
#include <unistd.h>
#include <sys/wait.h>
#include <string.h>
#include <sys/errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <ewoksys/ipc.h>
#include <ewoksys/klog.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/syscall.h>
#include <tinyjson/tinyjson.h>
#include <ewoksys/proto.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <ewokos_config.h>

#include "netd.h"
#include "platform.h"
#include "task.h"
#include "stack/util.h"
#include "stack/net.h"
#include "stack/ether.h"
#include "stack/ip.h"
#include "stack/arp.h"
#include "stack/dhcp.h"
#include "stack/loopback.h"
#include "stack/ether_tap.h"

static int network_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
    int cmd, proto_t* in, proto_t* out, void* p) {
    (void)dev;
    (void)fd;
    (void)p;
    return task_cntl(info->node, from_pid, cmd, in, out);
}

int network_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, int oflag, void* p){
    (void)dev;
    (void)oflag;
    (void)p;

    /*
     * Tasks are resolved through the live task_list keyed by the unique
     * anonymous node id, never through fsinfo.data (a duplicated/stale
     * FS_CMD_CLOSE can re-seed that blob with a freed pointer).
     */
    net_task_t *task = create_task(fd, from_pid, info->node);
    if(task == NULL) {
        if(errno == 0)
            errno = EAGAIN;
        slog("netd: network_open failed fd=%d from_pid=%d node=%u err=%d\n",
                fd, from_pid, info->node, errno);
        return -1;
    }
    return 0;
}

static int network_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)offset;
    (void)p;
    return task_read(info->node, buf, size);
}

static int network_write(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        const void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)offset;
    (void)p;
    return task_write(info->node, (const char*)buf, size);
}

static uint32_t network_check_poll_events(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)p;
    return task_poll_events(info->node);
}

static int network_dup(vdevice_t* dev, int from_fd, int from_pid, int dup_fd, int dup_pid,
        ewokos_addr_t node, fsinfo_t* fsinfo, void* p) {
    (void)dev;
    (void)from_fd;
    (void)from_pid;
    (void)dup_fd;
    (void)dup_pid;
    (void)p;
    (void)fsinfo;
    /*
     * /dev/net0 fds all share the device mount, but every open gets its
     * own anonymous VFS node and each socket task has its own lifetime.
     * Cross-process dup/fork clones fsinfo.data, so keep an explicit
     * per-task refcount here; otherwise the parent's close after fork can
     * leak or prematurely reap the accepted socket. Resolve the task via
     * the live task_list (keyed by the unique node id), never through the
     * caller-supplied fsinfo.data blob, which can be stale.
     */
    net_task_t *task = task_find_live_by_node(node);
    if(task != NULL) {
        /*
         * A dup on a task that is already closing (its last close raced a
         * delayed fork-time dup) must not resurrect it: bumping refs there
         * hands the child a ref to a task that is off the list the instant
         * the teardown proceeds, turning EBADF into a silent ref leak. The
         * sshd child re-owns the socket with its own synchronous dup() before
         * releasing the parent to close, so this path is a defensive backstop
         * rather than the primary ordering guarantee.
         */
        if(task->closing) {
            pthread_mutex_unlock(&task->lock);
            return 0;
        }
        task->refs++; /* task->lock already held by the lookup */
        pthread_mutex_unlock(&task->lock);
    } else {
            (void)node;
    }
    return 0;
}

static int network_close(vdevice_t* dev, int fd, int from_pid, ewokos_addr_t node, fsinfo_t* fsinfo,void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)p;
    /*
     * FS_CMD_CLOSE can legitimately arrive TWICE for one socket: the client's
     * close() delivers it directly, and vfsd's process-exit cleanup
     * (clear_zombie) delivers it again when the VFS slot removal lost the
     * race with KEV_PROC_EXIT at client shutdown. Resolve the task through
     * the live task_list instead of fsinfo.data: on the second close the
     * per-fd cache entry is already gone, the framework re-seeds fsinfo from
     * the caller's stale blob, and data still points at the freed task
     * (dereferencing it was the netd data-abort). A node that no longer
     * resolves to a live task is a stale/duplicate close -- drop it.
     */
    net_task_t *task = task_find_live_by_node(node);
    if(task == NULL) {
            (void)node;
        return 0;
    }
    /* task->lock held from the lookup. */
    bool mine = false;
    if(task->refs > 0) {
        task->refs--;
        mine = (task->refs == 0);
    }
    if(mine) {
        /*
         * Reject new operations before the lock drops: release_task()
         * drains the handlers still inflight and then frees the task.
         */
        task->closing = true;
    }
    pthread_mutex_unlock(&task->lock);

    if(!mine)
        return 0;

    if(fsinfo != NULL)
        fsinfo->data = 0;
    /*
     * Release ONLY on the close whose own decrement reached zero. A close
     * that merely observes refs==0 (already released by someone else) must
     * not re-enter release_task() on a task that may be mid-teardown.
     */
    release_task(task);
    return 0;
}

#define LOOPBACK_IP_ADDR "127.0.0.1"
#define LOOPBACK_NETMASK "255.0.0.0"

#define ETHER_TAP_IP_ADDR_DEFAULT "169.254.72.2"
#define ETHER_TAP_NETMASK_DEFAULT "255.255.0.0"
#define DEFAULT_GATEWAY_DEFAULT "169.254.72.1"

static char ETHER_TAP_NAME[16];
static char ETHER_TAP_IP_ADDR[16] = ETHER_TAP_IP_ADDR_DEFAULT;
static char ETHER_TAP_NETMASK[16] = ETHER_TAP_NETMASK_DEFAULT;
static char DEFAULT_GATEWAY[16] = DEFAULT_GATEWAY_DEFAULT;
static bool ETHER_TAP_USE_DHCP = true;

#define NET_CFG_DIR "/etc/network"

typedef struct {
    bool is_static;
    char ip[16];
    char netmask[16];
    char gateway[16];
} net_cfg_t;

typedef struct {
    net_cfg_t cfg;
    uint32_t ip;
    uint32_t netmask;
    uint32_t gateway;
    volatile int pending;
} net_cfg_req_t;

static struct net_device* g_eth_dev = NULL;
static struct ip_iface* g_eth_iface = NULL;
static char g_cfg_path[FS_FULL_NAME_MAX];
static volatile bool g_static_mode = false;
static net_cfg_req_t g_cfg_req;
static pthread_mutex_t g_cfg_lock = PTHREAD_MUTEX_INITIALIZER;

static void net_cfg_path(const char* net_dev, char* path, size_t size) {
    const char* base = strrchr(net_dev, '/');
    base = base != NULL ? base + 1 : net_dev;
    snprintf(path, size, NET_CFG_DIR "/%s.json", base);
}

static bool netmask_contiguous(uint32_t mask) {
    const uint8_t* b = (const uint8_t*)&mask;
    bool zero_seen = false;
    for(int i = 0; i < 4; i++) {
        for(int bit = 7; bit >= 0; bit--) {
            bool one = ((b[i] >> bit) & 1) != 0;
            if(one) {
                if(zero_seen)
                    return false;
            }
            else
                zero_seen = true;
        }
    }
    return true;
}

static bool parse_static_cfg(const char* ips, const char* masks,
        const char* gws, uint32_t* ip, uint32_t* mask, uint32_t* gw) {
    if(ips == NULL || masks == NULL)
        return false;
    if(ip_addr_pton(ips, ip) != 0 || ip_addr_pton(masks, mask) != 0)
        return false;
    if(*ip == IP_ADDR_ANY || *mask == IP_ADDR_ANY ||
            !netmask_contiguous(*mask))
        return false;
    *gw = IP_ADDR_ANY;
    if(gws != NULL && gws[0] != 0 && strcmp(gws, "0.0.0.0") != 0) {
        if(ip_addr_pton(gws, gw) != 0)
            return false;
        if((*gw & *mask) != (*ip & *mask))
            return false;
    }
    return true;
}

static bool load_net_config(const char* path, net_cfg_t* cfg) {
    memset(cfg, 0, sizeof(*cfg));
    json_var_t* obj = json_parse_file(path);
    if(obj == NULL)
        return false;
    const char* mode = json_get_str_def(obj, "mode", "dhcp");
    if(strcmp(mode, "static") == 0) {
        const char* ips = json_get_str_def(obj, "ip", "");
        const char* masks = json_get_str_def(obj, "netmask", "");
        const char* gws = json_get_str_def(obj, "gateway", "0.0.0.0");
        uint32_t ip, mask, gw;
        if(parse_static_cfg(ips, masks, gws, &ip, &mask, &gw)) {
            cfg->is_static = true;
            snprintf(cfg->ip, sizeof(cfg->ip), "%s", ips);
            snprintf(cfg->netmask, sizeof(cfg->netmask), "%s", masks);
            snprintf(cfg->gateway, sizeof(cfg->gateway), "%s",
                    gws[0] != 0 ? gws : "0.0.0.0");
        } else {
            slog("netd: invalid static config in %s, using DHCP\n", path);
        }
    }
    json_var_unref(obj);
    return true;
}

static bool save_net_config(const char* path, const net_cfg_t* cfg) {
    mkdir(NET_CFG_DIR, 0755);
    json_var_t* obj = json_var_new_obj(NULL, NULL);
    if(cfg->is_static) {
        json_var_add(obj, "mode", json_var_new_str("static"));
        json_var_add(obj, "ip", json_var_new_str(cfg->ip));
        json_var_add(obj, "netmask", json_var_new_str(cfg->netmask));
        json_var_add(obj, "gateway", json_var_new_str(cfg->gateway));
    } else {
        json_var_add(obj, "mode", json_var_new_str("dhcp"));
    }
    char* s = json_var_to_cstr(obj);
    json_var_unref(obj);
    if(s == NULL)
        return false;
    int fd = open(path, O_WRONLY|O_CREAT|O_TRUNC, 0644);
    if(fd < 0) {
        slog("netd: cannot write %s errno=%d\n", path, errno);
        free(s);
        return false;
    }
    int len = (int)strlen(s);
    bool ok = write(fd, s, len) == len;
    close(fd);
    free(s);
    if(!ok)
        slog("netd: short write on %s\n", path);
    return ok;
}

/* Runs on the main protocol thread (net_event_handler -> SIGINT softirq),
 * so DHCP list/iface/route changes never race the RX/timer engine. */
static int net_config_event(void* arg) {
    (void)arg;
    net_cfg_req_t req;
    pthread_mutex_lock(&g_cfg_lock);
    if(!g_cfg_req.pending) {
        pthread_mutex_unlock(&g_cfg_lock);
        return 0;
    }
    req = g_cfg_req;
    g_cfg_req.pending = 0;
    pthread_mutex_unlock(&g_cfg_lock);

    if(g_eth_dev == NULL || g_eth_iface == NULL)
        return 1;
    arp_cache_flush();
    if(req.cfg.is_static) {
        dhcp_enable(g_eth_dev, 0);
        if(ip_iface_configure(g_eth_iface, req.ip, req.netmask,
                req.gateway) != 0) {
            slog("netd: apply static config failed\n");
            return 1;
        }
        g_static_mode = true;
    } else {
        ip_iface_clear(g_eth_iface);
        g_static_mode = false;
        dhcp_enable(g_eth_dev, 1);
    }
    save_net_config(g_cfg_path, &req.cfg);
    slog("netd: mode=%s ip=%s netmask=%s gateway=%s\n",
            req.cfg.is_static ? "static" : "dhcp",
            req.cfg.is_static ? req.cfg.ip : "-",
            req.cfg.is_static ? req.cfg.netmask : "-",
            req.cfg.is_static ? req.cfg.gateway : "-");
    return 1;
}

static int setup(void)
{
    struct net_device *dev;
    struct ip_iface *iface;
    bool static_mode = !ETHER_TAP_USE_DHCP;
    net_cfg_t saved;

    net_cfg_path(ETHER_TAP_NAME, g_cfg_path, sizeof(g_cfg_path));
    if(ETHER_TAP_USE_DHCP && load_net_config(g_cfg_path, &saved) &&
            saved.is_static) {
        static_mode = true;
        memset(ETHER_TAP_IP_ADDR, 0, sizeof(ETHER_TAP_IP_ADDR));
        memset(ETHER_TAP_NETMASK, 0, sizeof(ETHER_TAP_NETMASK));
        memset(DEFAULT_GATEWAY, 0, sizeof(DEFAULT_GATEWAY));
        snprintf(ETHER_TAP_IP_ADDR, sizeof(ETHER_TAP_IP_ADDR), "%s", saved.ip);
        snprintf(ETHER_TAP_NETMASK, sizeof(ETHER_TAP_NETMASK), "%s", saved.netmask);
        snprintf(DEFAULT_GATEWAY, sizeof(DEFAULT_GATEWAY), "%s",
                saved.gateway[0] ? saved.gateway : "0.0.0.0");
    }

    if (net_init() == -1) {
        slog("net_init() failure");
        return -1;
    }

    dev = loopback_init();
    if (!dev) {
        slog("loopback_init() failure");
        return -1;
    }

    iface = ip_iface_alloc(LOOPBACK_IP_ADDR, LOOPBACK_NETMASK);
    if (!iface) {
        slog("ip_iface_alloc() failure");
        return -1;
    }
    if (ip_iface_register(dev, iface) == -1) {
        slog("ip_iface_register() failure");
        return -1;
    }

    dev = ether_tap_init(ETHER_TAP_NAME, NULL);
    if (!dev) {
        slog("ether_tap_init() failure");
        return -1;
    }

    iface = ip_iface_alloc(ETHER_TAP_IP_ADDR, ETHER_TAP_NETMASK);
    if (!iface) {
        slog("ip_iface_alloc() failure");
        return -1;
    }

    if (ip_iface_register(dev, iface) == -1) {
        slog("ip_iface_register() failure");
        return -1;
    }

    g_eth_dev = dev;
    g_eth_iface = iface;
    g_static_mode = static_mode;
    if(dhcp_run(dev) == -1) {
        slog("dhcp_run() failure");
        return -1;
    }
    if(net_event_subscribe(net_config_event, NULL) == -1) {
        slog("net_event_subscribe() failure");
        return -1;
    }

    /* Open all devices; the protocol engine runs on the main thread via
     * device_run()'s loop_step (network_loop_step), not a private thread. */
    if (net_run() == -1) {
        slog("net_run() failure");
        return -1;
    }

    if(static_mode) {
        uint32_t ipaddr, netmask, gateway;
        if(!parse_static_cfg(ETHER_TAP_IP_ADDR, ETHER_TAP_NETMASK,
                DEFAULT_GATEWAY, &ipaddr, &netmask, &gateway) ||
                ip_iface_configure(iface, ipaddr, netmask, gateway) != 0) {
            slog("netd: static config invalid or failed, using DHCP\n");
            ip_iface_clear(iface);
            g_static_mode = false;
            dhcp_enable(dev, 1);
        }
    } else {
        dhcp_enable(dev, 1);
    }

    return 0;
}

int gettimeofday_plat(struct timeval *tp, void *tzp){
    uint64_t usec;
    kernel_tic(NULL, &usec);

    tp->tv_sec = usec / 1000000;
    tp->tv_usec = usec % 1000000;
    return 0;
}

void mac2str(uint8_t *mac,  char* str){
    for(int i = 0; i < 6; i++){
        uint8_t val = mac[i];
        uint8_t hval = (val>>4)&0xf;
        uint8_t lval = val&0xf;

        if(hval <= 9)
            *str++ = hval + '0';
        else
            *str++ = hval - 10 + 'A';
        if(lval <= 9)
            *str++ = lval + '0';
        else
            *str++ = lval - 10 + 'A';
        *str++ = ':';
    }
    *(str - 1) = '\0';
}

char* network_devcmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
    (void)dev;
    (void)from_pid;
    (void)p;
    json_var_t* json_var = json_var_new_array();
    if(strcmp(argv[0], "set") == 0) {
        if(argc < 2) {
            json_var_unref(json_var);
            return strdup("err usage\n");
        }
        if(strcmp(argv[1], "dhcp") == 0) {
            pthread_mutex_lock(&g_cfg_lock);
            memset(&g_cfg_req, 0, sizeof(g_cfg_req));
            g_cfg_req.cfg.is_static = false;
            g_cfg_req.pending = 1;
            pthread_mutex_unlock(&g_cfg_lock);
            raise_softirq(SIGINT);
            json_var_unref(json_var);
            return strdup("ok\n");
        }
        if(strcmp(argv[1], "static") == 0) {
            const char* ips = argc > 2 ? argv[2] : "";
            const char* masks = argc > 3 ? argv[3] : "";
            const char* gws = argc > 4 ? argv[4] : "";
            uint32_t ip, mask, gw;
            if(!parse_static_cfg(ips, masks, gws, &ip, &mask, &gw)) {
                json_var_unref(json_var);
                return strdup("err invalid\n");
            }
            pthread_mutex_lock(&g_cfg_lock);
            memset(&g_cfg_req, 0, sizeof(g_cfg_req));
            g_cfg_req.cfg.is_static = true;
            snprintf(g_cfg_req.cfg.ip, sizeof(g_cfg_req.cfg.ip), "%s", ips);
            snprintf(g_cfg_req.cfg.netmask, sizeof(g_cfg_req.cfg.netmask),
                    "%s", masks);
            snprintf(g_cfg_req.cfg.gateway, sizeof(g_cfg_req.cfg.gateway),
                    "%s", gw != IP_ADDR_ANY ? gws : "0.0.0.0");
            g_cfg_req.ip = ip;
            g_cfg_req.netmask = mask;
            g_cfg_req.gateway = gw;
            g_cfg_req.pending = 1;
            pthread_mutex_unlock(&g_cfg_lock);
            raise_softirq(SIGINT);
            json_var_unref(json_var);
            return strdup("ok\n");
        }
        json_var_unref(json_var);
        return strdup("err mode\n");
    }
    /* powerd sleep/wake fan-out: raise the idle poll cadence while the board
     * sleeps so this core can stay PSCI-parked; real traffic keeps the fast
     * path and the tap poll still wakes on the RX edge. */
    if(strcmp(argv[0], "sleep") == 0) {
        intr_set_sleep(1);
        json_var_unref(json_var);
        return strdup("sleep\n");
    }
    if(strcmp(argv[0], "wake") == 0) {
        intr_set_sleep(0);
        json_var_unref(json_var);
        return strdup("wake\n");
    }
    if(strcmp(argv[0], "ip") == 0) {
        struct ip_iface *iface =  NULL;
        while(true){
            iface = ip_iface_itor(iface);
            if(iface == NULL)
                break;
            char unicast[16];
            char netmask[16];	
            char broadcast[16];
            char gateway[16];
            char mac[ETHER_ADDR_STR_LEN];
            ip_addr_ntop(iface->unicast, unicast, sizeof(unicast));
            ip_addr_ntop(iface->netmask, netmask, sizeof(netmask));
            ip_addr_ntop(iface->broadcast, broadcast, sizeof(broadcast));
            ip_addr_ntop(iface->gateway, gateway, sizeof(gateway));
            ether_addr_ntop(iface->iface.dev->addr, mac, sizeof(mac));
            const char* mode = "none";
            if(iface == g_eth_iface)
                mode = g_static_mode ? "static" : "dhcp";

            json_var_t* var_ip = json_var_new_obj(NULL, NULL);
            json_var_add(var_ip, "ip", json_var_new_str(unicast));
            json_var_add(var_ip, "netmask", json_var_new_str(netmask));
            json_var_add(var_ip, "broadcast", json_var_new_str(broadcast));
            json_var_add(var_ip, "gateway", json_var_new_str(gateway));
            json_var_add(var_ip, "mac", json_var_new_str(mac));
            json_var_add(var_ip, "mode", json_var_new_str(mode));
            json_var_array_add(json_var, var_ip);
        }
    }
    char* ret = json_var_to_cstr(json_var);
    json_var_unref(json_var);
    return ret;
}

/*
 * One protocol-engine round (packet RX, timers, deferred VFS wakeup flush
 * plus the adaptive sleep), driven by device_run() on the main thread.
 */
static int network_loop_step(vdevice_t* dev, void* p) {
    (void)dev;
    (void)p;
    intr_step();
    return 0;
}

static int network_mounted(vdevice_t* dev, ewokos_addr_t node, void* p) {
    start_task();
    if(setup() != 0) {
        return -1;
    }
    return 0;
}

int main(int argc, char** argv) {
    const char* mnt_point = argc > 1 ? argv[1]: "/dev/net0";
    const char* net_dev = argc > 2 ? argv[2]: "/dev/eth0";
    uint8_t mac[6];

    if (argc > 3) {
        if (argc < 6) {
            fprintf(stderr, "usage: %s [mnt_point] [net_dev] [ip netmask gateway]\n", argv[0]);
            return -1;
        }
        strncpy(ETHER_TAP_IP_ADDR, argv[3], sizeof(ETHER_TAP_IP_ADDR)-1);
        strncpy(ETHER_TAP_NETMASK, argv[4], sizeof(ETHER_TAP_NETMASK)-1);
        strncpy(DEFAULT_GATEWAY, argv[5], sizeof(DEFAULT_GATEWAY)-1);
        ETHER_TAP_USE_DHCP = false;
    }

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "networkd");
    strcpy(ETHER_TAP_NAME, net_dev);

    pthread_mutex_init(&task_list_lock, NULL);
        
    dev.mounted = network_mounted;
    dev.fcntl = network_fcntl;
    dev.open = network_open;
    dev.dup = network_dup;
    dev.read = network_read;
    dev.write = network_write;
    dev.close = network_close;
    dev.cmd = network_devcmd;
    dev.check_poll_events = network_check_poll_events;
    dev.loop_step = network_loop_step;
    dev.loop_step_threaded = false;
    /*
     * IPC_MULTI_TASK: handlers run concurrently on the kernel worker pool
     * and never touch the main context, which is left free to drive the
     * protocol engine through loop_step -- netd spawns no thread of its own.
     * All shared state is guarded (task_list_lock/task->lock here,
     * socks_lock and the stack mutex inside the stack, _files_lock in the
     * vdevice framework); blocking socket ops never park a pool worker --
     * they return VFS_ERR_RETRY and are re-armed by stack wakeups.
     */
    device_run(&dev, mnt_point, FS_TYPE_ANNOUNIMOUS | FS_TYPE_CHAR, 0666, true);
    pthread_mutex_destroy(&task_list_lock);
    return 0;
}
