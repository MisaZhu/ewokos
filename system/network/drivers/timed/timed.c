#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <ewoksys/vfs.h>
#include <ewoksys/proc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/kernel_tic.h>
#include <ntpc/ntpc.h>
#include <ewoksys/sys.h>
#include <ewoksys/mmio.h>

static uint32_t _time_sec_init = 0;
static time_t _time_init = 0;
static uint32_t _next_sync_sec = 0;

#define TIME_SYNC_INTERVAL_SEC 600
#define TIME_SYNC_RETRY_MIN_SEC 5 

static int time_dcntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p) {
    (void)dev;
    (void)p;
    if(cmd != 0 || _time_init == 0) {
        PF->addi(ret, -1);
        return -1;
    }

    uint32_t current_time_sec;
    kernel_tic(&current_time_sec, NULL);
    time_t time = _time_init + current_time_sec - _time_sec_init;
    PF->addi(ret, 0)->addi(ret, time);
    return 0;
}

static int time_loop(vdevice_t* dev, void* p) {
    (void)dev;
    uint32_t current_time_sec;
    kernel_tic(&current_time_sec, NULL);

    if(_next_sync_sec != 0 && current_time_sec < _next_sync_sec) {
        usleep(300000);
        return 0;
    }

    if(_time_init == 0 || (current_time_sec - _time_sec_init) > TIME_SYNC_INTERVAL_SEC) {
        time_t t = ntpc_get_time(DEFAULT_NTP_SERVER, DEFAULT_NTP_PORT);
        if(t > 0) {
            _time_init = t;
            kernel_tic(&_time_sec_init, NULL);
            _next_sync_sec = _time_sec_init + TIME_SYNC_INTERVAL_SEC;
        }
        else {
            // Before the first successful sync, retry every 5 seconds.
            // After we have a valid time, fall back to the normal sync interval.
            if(_time_init == 0) {
                _next_sync_sec = current_time_sec + TIME_SYNC_RETRY_MIN_SEC;
            }
            else {
                _next_sync_sec = current_time_sec + TIME_SYNC_INTERVAL_SEC;
            }
        }
    }
    usleep(300000);
    return 0;
}

/* QEMU virt exposes the PL031 data register at 0x09010000.  Seed
 * /dev/time even on offline boots. As with a successful NTP response,
 * keep time from the kernel tick until the next network refresh. */
static void seed_rtc(void) {
#if defined(__aarch64__)
    sys_info_t info = {0};
    sys_get_sys_info(&info);
    if(strcmp(info.machine, "virt") != 0 || info.mmio.phy_base != 0x08000000)
        return;
    ewokos_addr_t rtc = mmio_map_offset(0x01010000, 0x1000);
    if(!rtc)
        return;
    uint32_t seconds = get32(rtc);
    if(seconds == 0 || seconds == UINT32_MAX)
        return;
    kernel_tic(&_time_sec_init, NULL);
    _time_init = seconds;
    _next_sync_sec = _time_sec_init + TIME_SYNC_INTERVAL_SEC;
#endif
}

int main(int argc, char** argv) {
    const char* mnt_point = "/dev/time";
    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "time");
    dev.dev_cntl = time_dcntl;
    dev.loop_step = time_loop;

    seed_rtc();
    device_run(&dev, mnt_point, FS_TYPE_CHAR, 0666, false);
    return 0;
}
