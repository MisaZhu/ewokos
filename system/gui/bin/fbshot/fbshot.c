#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <setjmp.h>
#include <png.h>
#include <displayman/displayman.h>
#include <display/display.h>

static int write_png(const char* path, const graph_t* g) {
    FILE* fp = fopen(path, "wb");
    if(fp == NULL) {
        printf("fbshot: cannot open %s\n", path);
        return -1;
    }

    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if(png == NULL) {
        fclose(fp);
        return -1;
    }
    png_infop info = png_create_info_struct(png);
    if(info == NULL) {
        png_destroy_write_struct(&png, NULL);
        fclose(fp);
        return -1;
    }

    uint8_t* row = NULL;
    if(setjmp(png_jmpbuf(png))) {
        printf("fbshot: png write error\n");
        free(row);
        png_destroy_write_struct(&png, &info);
        fclose(fp);
        return -1;
    }

    png_init_io(png, fp);
    png_set_IHDR(png, info, (png_uint_32)g->w, (png_uint_32)g->h, 8,
            PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
            PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);

    row = (uint8_t*)malloc((size_t)g->w * 3);
    if(row == NULL) {
        printf("fbshot: out of memory\n");
        png_destroy_write_struct(&png, &info);
        fclose(fp);
        return -1;
    }

    for(int y = 0; y < g->h; y++) {
        const uint32_t* src = g->buffer + (size_t)y * (size_t)g->w;
        for(int x = 0; x < g->w; x++) {
            uint32_t c = src[x];
            row[x * 3 + 0] = (uint8_t)((c >> 16) & 0xff);
            row[x * 3 + 1] = (uint8_t)((c >> 8) & 0xff);
            row[x * 3 + 2] = (uint8_t)(c & 0xff);
        }
        png_write_row(png, row);
    }
    png_write_end(png, NULL);
    free(row);
    png_destroy_write_struct(&png, &info);
    fclose(fp);
    return 0;
}

int main(int argc, char** argv) {
    /* Default to tmpfs so a bare invocation never drops a PNG onto the
       persistent rootfs (NVMe); an explicit path argument still wins. */
    const char* path = (argc > 1 && argv[1][0] != 0) ? argv[1] : "/tmp/fbshot.png";

    display_t disp;
    if(displayman_open("/dev/displayman", 0, &disp) != 0) {
        printf("fbshot: open display failed\n");
        return 1;
    }

    if(display_fetch_graph(&disp) == NULL || disp.g == NULL) {
        printf("fbshot: map framebuffer failed\n");
        display_close(&disp);
        return 1;
    }

    graph_t* g = disp.g;
    int res = write_png(path, g);
    if(res == 0)
        printf("fbshot: saved %s (%dx%d)\n", path, g->w, g->h);

    display_close(&disp);
    return res == 0 ? 0 : 1;
}
