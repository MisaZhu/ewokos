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
#include <ewoksys/klog.h>
#include <stdint.h>


#if defined(__x86_64__) || defined(__i386__)
static inline uint8_t pio_inb(uint16_t port) {
    uint8_t v;
    __asm__ volatile ("inb %1, %0" : "=a"(v) : "Nd"(port));
    return v;
}
static inline void pio_outb(uint16_t port, uint8_t v) {
    __asm__ volatile ("outb %0, %1" : : "a"(v), "Nd"(port));
}
static uint8_t cmos_rd(uint8_t reg) {
    pio_outb(0x70, (uint8_t)(reg & 0x7fu));
    usleep(2);
    return pio_inb(0x71);
}
static uint8_t bcd2bin(uint8_t v) {
    return (uint8_t)((v & 0x0fu) + ((v >> 4) * 10u));
}
static int64_t rtc_days_from_civil(int y, unsigned m, unsigned d) {
    y -= m <= 2;
    const int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (m + (m > 2 ? (unsigned)-3 : 9u)) + 2u) / 5u + d - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}
static time_t rtc_epoch(void) {
    for(int i = 0; i < 100000; i++) {
        if(!(cmos_rd(0x0a) & 0x80u))
            break;
        usleep(10);
    }
    uint8_t sec = cmos_rd(0x00), min = cmos_rd(0x02), hour = cmos_rd(0x04);
    uint8_t day = cmos_rd(0x07), mon = cmos_rd(0x08), year = cmos_rd(0x09);
    uint8_t century = cmos_rd(0x32);
    uint8_t st = cmos_rd(0x0b);
    int pm = 0;
    if(!(st & 0x02u)) {
        pm = (hour & 0x80u) != 0;
        hour &= 0x7fu;
    }
    if(!(st & 0x04u)) {
        sec = bcd2bin(sec); min = bcd2bin(min); hour = bcd2bin(hour);
        day = bcd2bin(day); mon = bcd2bin(mon); year = bcd2bin(year);
        if(century != 0xffu)
            century = bcd2bin(century);
    }
    if(!(st & 0x02u)) {
        if(hour == 12) hour = 0;
        if(pm) hour += 12;
    }
    int yy;
    if(century != 0xffu && century <= 99u)
        yy = (int)century * 100 + year;
    else
        yy = (year < 70u ? 2000 : 1900) + year;
    if(mon < 1 || mon > 12 || day < 1 || day > 31 || hour > 23 ||
            min > 59 || sec > 59)
        return 0;
    return (time_t)(rtc_days_from_civil(yy, mon, day) * 86400 +
            (int64_t)hour * 3600 + (int64_t)min * 60 + sec);
}
#else
static time_t rtc_epoch(void) {
    return 0;
}
#endif

static uint32_t _time_sec_init = 0;
static time_t _time_init = 0;
static uint32_t _next_sync_sec = 0;
static int _rtc_tried = 0;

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

    if(_time_init == 0 && !_rtc_tried) {
        _rtc_tried = 1;
        time_t rtc = rtc_epoch();
        if(rtc > 0) {
            _time_init = rtc;
            kernel_tic(&_time_sec_init, NULL);
            _next_sync_sec = _time_sec_init + TIME_SYNC_INTERVAL_SEC;
            slog("timed: seeded from rtc epoch=%lld\n", (long long)rtc);
        }
    }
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
