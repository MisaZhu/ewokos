#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef int vdevice_t;
typedef uintptr_t ewokos_addr_t;
static bool _ready, _powered, succeed;
static unsigned attempts, loads, polls, sleeps;
static uint64_t now;
static uint64_t kernel_tic_ms(int zone) { assert(zone == 0); return now; }
static void bt_known_load(void) { ++loads; }
static int bt_known_dedup_le(void) { return 0; }
static void bt_known_save(void) { assert(false); }
static void bt_known_seed_devices(void) {}
static void bt_help_emit(void) {}
static void bt_autoconnect_known(void) { assert(_ready && _powered); }
static void bt_emit(const char *fmt, ...) { (void)fmt; }
static void slog(const char *fmt, ...) { (void)fmt; }
static int bt_driver_init(void) {
    ++attempts;
    now += 123;
    _ready = succeed;
    return succeed ? 0 : -1;
}
#if GK_BT_INIT_BACKOFF
static void usleep(unsigned us) { assert(us > 0); ++sleeps; }
#endif

#include "bringup.h"

static int step(void) {
#include "step.h"
    ++polls;
    return 0;
}

static int command(int argc, const char **argv, char *ret, size_t ret_sz) {
    const char *cmd, *arg1, *arg2;
#include "command.h"
    (void)arg1;
    (void)arg2;
    return 1; /* passed to the ordinary command dispatcher */
}

static void expect(const char *verb, const char *prefix) {
    char reply[128] = {0};
    unsigned start = attempts;
    assert(command(1, &verb, reply, sizeof reply) == (prefix == NULL));
    assert(attempts == start);
    if (prefix)
        assert(strncmp(reply, prefix, strlen(prefix)) == 0);
}

int main(void) {
    assert(bt_mounted(NULL, 0, NULL) == 0 && attempts == 0);
    assert(!_reopen_recovery);
    now = UINT64_MAX - 1000; /* first retry crosses clock wrap */
    step();
    assert(attempts == 1);
    expect("open", "open_busy");
    for (unsigned i = 0; i < 3; ++i) {
        now += (3000u << (GK_BT_INIT_BACKOFF ? i : 0)) - 1;
        step();
        assert(attempts == i + 1);
        ++now;
        step();
        assert(attempts == i + 2);
    }
    assert(loads == 1);
#if GK_BT_INIT_BACKOFF
    for (unsigned i = 0; i < 20; ++i) {
        now += 60000;
        step();
    }
    assert(attempts == 4 && polls == 0 && sleeps == 27);
    expect("state", NULL);
    expect("scan", "scan_busy");
    expect("open", "open_begin");
    expect("on", "on_busy");
    step();
    now += 60000;
    step();
    assert(attempts == 5 && !polls);
    expect("on", "open_begin");
    succeed = true;
    step();
    assert(attempts == 6 && polls == 1 && _ready && _powered && loads == 1);
    step();
    assert(attempts == 6 && polls == 2);
    _ready = _powered = false; /* normal close and deferred reopen */
    step();
    assert(polls == 2);
    _open_pending = true;
    step();
    assert(attempts == 7 && polls == 3 && _ready && _powered);
    puts("Gaokun3 bounded retries, idle transport and manual recovery passed");
#else
    now += 3000;
    step();
    assert(attempts == 5 && polls == 8 && !sleeps);
    expect("on", "on_busy");
    puts("Generic Bluetooth three-second continuous retry passed");
#endif
}
