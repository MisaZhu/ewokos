/* Offline Motion JPEG. Build the SOI index once for the packaged FFmpeg
 * stream. Entropy coded data escapes ff as ff 00. The file has no EXIF
 * thumbnails. Keep one decoded image for paused and occluded redraws. */
#include <graph/graph_jpeg.h>
#include <stdio.h>
#include <stdlib.h>
#include "nsh.h"

enum { FRAME_COUNT = 50 };
static uint8_t *stream;
static size_t offsets[FRAME_COUNT + 1];
static graph_t *image;
static int current = -1;

void nsh_video_close(void) {
    free(stream);
    stream = NULL;
    if (image) graph_free(image);
    image = NULL;
    current = -1;
}

static int index_video(void) {
    FILE *f = fopen("/apps/nsh/res/flower.mjpg", "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *data = n > 0 && n < 2097152 ? malloc(n) : NULL;
    int ok = data && fread(data, 1, n, f) == (size_t)n;
    fclose(f);
    int count = 0;
    if (ok) {
        for (long i = 0; i+1 < n; ++i) {
            if (data[i] != 0xff || data[i+1] != 0xd8) continue;
            if (count == FRAME_COUNT) { ok = 0; break; }
            offsets[count++] = i;
        }
    }
    if (!ok || count != FRAME_COUNT) {
        free(data);
        return 0;
    }
    offsets[count] = n;
    stream = data;
    return 1;
}

int nsh_video_frame(int index, int x, int y, int w, int h) {
    if (index < 0 || index >= FRAME_COUNT || (!stream && !index_video())) return 0;
    if (index != current) {
        graph_t *next = jpeg_image_new_from_data(stream + offsets[index], offsets[index+1] - offsets[index]);
        if (!next) return 0;
        if (image) graph_free(image);
        image = next;
        current = index;
        if (nsh_gallery_test()) printf("NSH_VIDEO decoded=%d %dx%d\n",index,image->w,image->h);
    }
    nsh_video_blit(image,x,y,w,h);
    return 1;
}
