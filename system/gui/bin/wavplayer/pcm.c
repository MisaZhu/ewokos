
#define TAG "asound-lib"

#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <sys/errno.h>
#include <sys/types.h>
#include <ewoksys/klog.h>
#include <ewoksys/vdevice.h>

#include "pcm.h"
#include "utils.h"

#define CTRL_PCM_DEV_HW				(0xF0)
#define CTRL_PCM_DEV_HW_FREE			(0xF1)
#define CTRL_PCM_DEV_PRPARE			(0xF2)
#define CTRL_PCM_BUF_AVAIL			(0xF3)
#define PCM_WAIT_SLEEP_MS			(1)

static int pcm_prepare(struct pcm *pcm);

static int pcm_param_set(struct pcm *pcm, struct pcm_config *config)
{
    proto_t in, out;
    PF->init(&in)->add(&in, config, sizeof(struct pcm_config));
    PF->init(&out);
    int ret = 0;
    LOGV("+pcm_param_set() in_size:%d", sizeof(struct pcm_config));
    ret = dev_cntl(pcm->name, CTRL_PCM_DEV_HW, &in, &out);
    LOGV("-pcm_param_set() in_size:%d", sizeof(struct pcm_config));
    if(ret == 0) {
        ret = proto_read_int(&out);
    }

    PF->clear(&in);
    PF->clear(&out);
    return ret;
}


static int pcm_buf_avail(struct pcm *pcm)
{
    proto_t in, out;
    PF->init(&in);
    PF->init(&out);
    int ret = 0;

    ret = dev_cntl(pcm->name, CTRL_PCM_BUF_AVAIL, &in, &out);
    if(ret == 0) {
        ret = proto_read_int(&out);
    }

    PF->clear(&in);
    PF->clear(&out);
    return ret;
}

static int support_rate(unsigned int rate) {
    switch (rate) {
    case 8000:
    case 11025:
    case 16000:
    case 22050:
    case 24000:
    case 32000:
    case 44100:
    case 48000:
    case 88200:
    case 96000:
    case 176400:
    case 192000:
        return true;
    }
    return false;
}

static int support_channels(unsigned int channels) {
    if (channels < 1 || channels > 8) {
        return false;
    }
    return true;
}

static int support_bit_depth(unsigned int bit_depth) {
    switch (bit_depth)
    {
    case 8:
    case 16:
    case 20:
    case 24:
    case 32:
        return true;
    default:
        return false;
    }
}

static int is_valid_config(struct pcm_config *config)
{
    if (!support_bit_depth(config->bit_depth) ||
        !support_channels(config->channels) ||
        !support_rate(config->rate)) {
        LOGE("%s() Unsupport config! bit:%d channels:%d rate:%d\n", __func__,
            config->bit_depth, config->channels, config->rate);
        return false;
    }

    if (config->period_size == 0 || config->period_count == 0) {
        LOGE("%s() Unsupport config! period_size:%d period_count:%d\n", __func__,
            config->period_size, config->period_count);
        return false;
    }

    if (config->start_threshold == 0) {
        config->start_threshold = config->period_size;
    }

    if (config->stop_threshold == 0) {
        config->stop_threshold = config->period_size * config->period_count;
    }
    return true;
}

struct pcm* pcm_open(const char *name, struct pcm_config *config)
{
    struct pcm* pcm;

    if (!is_valid_config(config)) {
        LOGE("%s() Error! Can't support config!", __func__);
        return NULL;
    }

    pcm = calloc(1, sizeof(struct pcm));
    if (pcm == NULL) {
        return NULL;
    }

    strncpy(pcm->name, name, 31);
    memcpy(&pcm->config, config, sizeof(struct pcm_config));
    pcm->framesize = config->channels * ((config->bit_depth + 7) / 8);

    pcm->fd = open(name, O_RDWR);
    if (pcm->fd < 0) {
        printf("wavplayer: open %s failed errno=%d\n", name, errno);
        free(pcm);
        return NULL;
    }

    int temp = pcm_param_set(pcm, &pcm->config);
    if (temp != 0) {
        printf("wavplayer: hw_params %dHz %dbit %dch failed rc=%d\n",
                pcm->config.rate, pcm->config.bit_depth,
                pcm->config.channels, temp);
        close(pcm->fd);
        free(pcm);
        return NULL;
    }

    return pcm;
}

static int pcm_try_write(struct pcm *pcm, const void* data, unsigned int count)
{
    if (count == 0) {
        return 0;
    }

    /*
     * Returns bytes actually written (>= 0) or a negative errno. The
     * server uses partial-write semantics: an XRUN mid-write returns
     * the bytes consumed so far, so the caller must advance by the
     * returned count instead of treating a short write as an error.
     */
    if (pcm->running == 0) {
        int err = pcm_prepare(pcm);
        if (err != 0) {
            return err;
        }

        int written = write(pcm->fd, data, count);
        if (written < 0) {
            LOGW("%s() 1st write(fd) Fail! err:%d\n", __func__, written);
            return written;
        }
        if (written > 0) {
            pcm->running = 1;
        }
        return written;
    }

    return write(pcm->fd, data, count);
}

/*
* return value:
* 	ret >= 0: mean PCM is running, available size = ret
*	ret < 0: mean PCM enter not running state, then can't write again
*/
int wait_avail(struct pcm *pcm, int *avail, int time_out_ms)
{
    *avail = 0;
    int ret = 0;
    int period_bytes = pcm->config.period_size * pcm->framesize;
    int min_avail = period_bytes / 4;
    int max_try_count = time_out_ms / PCM_WAIT_SLEEP_MS;
    int try_count = 0;

    if (min_avail < pcm->framesize) {
        min_avail = pcm->framesize;
    }

    for(;;) {
        ret = pcm_buf_avail(pcm);
        if (ret < 0) {
            LOGW("%s() PCM Not Running! break! err:%d\n",__func__, ret);
            break;
        }

        if (ret >= min_avail) {
            *avail = ret;
            break;
        }

        if(try_count++ >= max_try_count) {
            LOGW("%s() Timeout %dMs, count %d\n",__func__, time_out_ms, try_count);
            break;
        }

        if (pcm->hook != NULL) {
            pcm->hook(pcm->private);
        } else {
            usleep(PCM_WAIT_SLEEP_MS * 1000);
        }
    }

    return ret;
}

int pcm_write(struct pcm *pcm, const void* data, unsigned int count) {
    int period_bytes = 0;
    int avail = 0;
    int bytes = (int)count;
    int written = 0;
    int offset = 0;
    int copy_bytes = 0;
    int ret = 0;
    int xrun_retry = 0;

    period_bytes = pcm->config.period_size * pcm->framesize;
    copy_bytes = bytes < period_bytes ? bytes : period_bytes;
    while (bytes > 0) {
        ret = wait_avail(pcm, &avail, 2000/*Ms*/);
        if (ret == -EPIPE) {
            /*
             * XRUN: the server stays in XRUN state (buf_avail keeps
             * returning -EPIPE) until we explicitly re-prepare, so a
             * bare continue would spin on IPC forever. Recover here
             * and bound the retries in case prepare keeps failing.
             */
            if (xrun_retry++ >= 5) {
                LOGE("%s() XRUN recover fail! give up\n", __func__);
                break;
            }
            copy_bytes = (bytes < period_bytes ? bytes : period_bytes);
            pcm->prepared = 0;
            pcm->running = 0;
            if (pcm_prepare(pcm) != 0) {
                usleep(10000);
            }
            /*If hanppen xrun then go 1st write*/
            continue;
        }

        if (ret < 0 || (avail == 0)) {
            break;
        }

        copy_bytes = bytes < avail ? bytes : avail;

        ret = pcm_try_write(pcm, data + offset, copy_bytes);
        if (ret == -EPIPE) {
            /* XRUN hit inside write(): recover the same way */
            if (xrun_retry++ >= 5) {
                LOGE("%s() XRUN recover fail! give up\n", __func__);
                break;
            }
            pcm->prepared = 0;
            pcm->running = 0;
            if (pcm_prepare(pcm) != 0) {
                usleep(10000);
            }
            continue;
        }
        if (ret < 0) {
            break;
        }
        /*
         * Only real write progress proves the XRUN recovery worked;
         * wait_avail succeeds right after re-prepare even when the
         * engine is wedged, so resetting there defeats the retry cap.
         */
        if (ret > 0) {
            xrun_retry = 0;
        }
        offset += ret;
        written += ret;
        bytes -= ret;
        copy_bytes = bytes < period_bytes ? bytes : period_bytes;
    }

    return (written == (int)count ? 0 : -1);
}


int pcm_close(struct pcm *pcm)
{
    if (pcm == NULL) {
        return 0;
    }

    close(pcm->fd);
    free(pcm);
    return 0;
}

static int pcm_prepare(struct pcm *pcm)
{
    if (pcm->prepared) {
        return 0; //already prepared
    }

    proto_t in, out;
    PF->init(&in);
    PF->init(&out);
    int ret = dev_cntl(pcm->name, CTRL_PCM_DEV_PRPARE, &in, &out);
    if(ret == 0) {
        ret = proto_read_int(&out);
    }
    PF->clear(&in);
    PF->clear(&out);

    if (ret == 0) {
        pcm->prepared = 1;
    } else {
        LOGE("pcm_prepare() fail! ret =%d\n", ret);
    }
    return ret;
}

void set_pcm_hook(struct pcm *pcm, pcm_hook_t func, void *data)
{
    pcm->hook = func;
    pcm->private = data;
}

void dump_pcm_config(struct pcm_config *config) {
    LOGD("dump_pcm_config() bits %d rate %d channels %d period_size %d period_count %d start_threshold %d stop_threshold%d\n",
    config->bit_depth,
    config->rate,
    config->channels,
    config->period_size,
    config->period_count,
    config->start_threshold,
    config->stop_threshold);
}
