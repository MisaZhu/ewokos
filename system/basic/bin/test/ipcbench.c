#include <ewoksys/ipc_router.h>
#include <ewoksys/kernel_tic.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAMPLES 32
#define STEADY_SAMPLES 15
#define REGION_BYTES 32768
static unsigned char reference[REGION_BYTES];
static const char* modes[] = {"auto", "legacy", "packet", "region"};

static int run(int fd, size_t size, int registered) {
    unsigned char* p = registered ? io_alloc(size) : malloc(size);
    if(!p)
        return 1;
    ipc_route_stats_t before[IPC_ROUTE_COUNT], after[IPC_ROUTE_COUNT];
    uint32_t times[SAMPLES];
    const int mode = ipc_router_get_mode();
    const int verify = !registered && size == REGION_BYTES;
    uint32_t first = 0, steady[STEADY_SAMPLES];
    ipc_router_region_stats_t start, finish;
    if(verify && mode == IPC_MODE_AUTO)
        ipc_router_region_stats(&start);
    ipc_router_stats(before);
    int rc = 0;
    for(unsigned i = 0; i < SAMPLES; i++) {
        uint64_t a, b;
        /* Force a stale or short copy to differ even on repeated reads. */
        if(verify)
            for(size_t k = 0; k < size; k++)
                p[k] = (unsigned char)~reference[k];
        if(lseek(fd, 0, SEEK_SET) < 0 || kernel_tic_nsec(&a) ||
                read(fd, p, size) != (ssize_t)size || kernel_tic_nsec(&b) || b < a) {
            rc = 1;
            break;
        }
        if(verify && memcmp(reference, p, size)) {
            printf("ipcbench: FAIL %s data mismatch sample=%u\n", modes[mode], i);
            rc = 1;
            break;
        }
        if(!i) first = b-a;
        if(verify && i >= SAMPLES - STEADY_SAMPLES)
            steady[i - (SAMPLES - STEADY_SAMPLES)] = b-a;
        unsigned j = i;
        while(j && times[j-1] > b-a) {
            times[j] = times[j-1];
            --j;
        }
        times[j] = b-a;
    }
    ipc_router_stats(after);
    if(verify && mode == IPC_MODE_AUTO)
        ipc_router_region_stats(&finish);
    if(!rc) {
        printf("%u %s %u %u", (unsigned)size, registered ? "pool" : "heap",
                times[SAMPLES/2], times[SAMPLES-1]);
        for(unsigned i = 0; i < IPC_ROUTE_COUNT; i++)
            printf(" %u", after[i].calls - before[i].calls);
        printf("\n");
        if(verify) {
            /* Exclude exactly one first sample from the sorted row. */
            unsigned mid = (SAMPLES-1)/2;
            uint32_t hot = times[mid + (first <= times[mid])];
            printf("ipcbench-%s: first_ns=%u warm_n=%u warm_median_ns=%u verified=%u\n",
                   modes[mode], first, SAMPLES-1, hot, SAMPLES);
            /* Same final window for all modes. No extra reads or warmup. */
            for(unsigned k = 1; k < STEADY_SAMPLES; k++) {
                uint32_t value = steady[k];
                unsigned j = k;
                while(j && steady[j-1] > value) {
                    steady[j] = steady[j-1];
                    --j;
                }
                steady[j] = value;
            }
            uint64_t sum = 0;
            for(unsigned k = 0; k < SAMPLES; k++)
                sum += times[k];
            printf("ipcbench-window: mode=%s last_n=%u median_ns=%u mean32_ns=%u\n",
                   modes[mode], STEADY_SAMPLES, steady[STEADY_SAMPLES/2], (unsigned)(sum/SAMPLES));
            if(mode == IPC_MODE_AUTO)
                printf("ipcbench-auto-region: registrations=%u submitted=%u hits=%u failures=%u\n",
                       finish.registrations-start.registrations, finish.submissions-start.submissions,
                       finish.hits-start.hits, finish.failures-start.failures);
        }
    }
    if(registered)
        io_free(p);
    else
        free(p);
    return rc;
}

int main(int argc, char** argv) {
    int fd = open(argc > 1 ? argv[1] : "/bin/msgtest", O_RDONLY);
    if(fd < 0)
        return 1;
    static const unsigned sizes[] = {64, 256, 1024, 4096, 16384, 65536};
    printf("ipcbench: repeated file reads, 32 samples per row\n");
    printf("bytes mem median_ns max_ns proto shm dma inline borrow ring\n");
    for(unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); i++) {
        if(run(fd, sizes[i], 0) || run(fd, sizes[i], 1)) {
            close(fd);
            printf("ipcbench: FAIL (need readable file >=64 KiB)\n");
            return 1;
        }
    }
    /* Read the immutable reference before collecting any mode's counters. */
    int saved = ipc_router_set_mode(IPC_MODE_LEGACY);
    int valid = lseek(fd, 0, SEEK_SET) == 0 &&
                read(fd, reference, sizeof(reference)) == (ssize_t)sizeof(reference);
    ipc_router_set_mode(saved);
    if(!valid) {
        close(fd);
        printf("ipcbench: FAIL reference read\n");
        return 1;
    }
    for(int mode = IPC_MODE_AUTO; mode <= IPC_MODE_PACKET; mode++) {
        ipc_router_set_mode(mode);
        printf("ipcbench: %s\n", modes[mode]);
        if(run(fd, 32768, 0) || run(fd, 32768, 1)) {
            printf("ipcbench: FAIL\n");
            return 1;
        }
    }
    ipc_router_region_stats_t a, b;
    ipc_router_trim_regions();
    ipc_router_region_stats(&a);
    ipc_router_set_mode(IPC_MODE_REGION);
    printf("ipcbench: region\n");
    int failed = run(fd, 32768, 0);
    ipc_router_region_stats(&b);
    ipc_router_trim_regions();
    printf("ipcbench: registrations=%u submitted=%u hits=%u failures=%u\n",
            b.registrations-a.registrations, b.submissions-a.submissions,
            b.hits-a.hits, b.failures-a.failures);
    ipc_router_set_mode(saved);
    if(failed || b.hits-a.hits != SAMPLES-1 || b.submissions-a.submissions != SAMPLES) {
        close(fd);
        printf("ipcbench: FAIL (need region-capable filesystem)\n");
        return 1;
    }
    close(fd);
    printf("ipcbench: PASS\n");
    return 0;
}
