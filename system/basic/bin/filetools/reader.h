#ifndef FILETOOLS_READER_H
#define FILETOOLS_READER_H
#include <stdio.h>

/* EwokOS fgetc issues a VFS read per byte. Buffer regular files and keep
 * stdin interactive. Only one file is scanned at a time in either tool. */
static unsigned char bytes[8192];
static size_t offset, available;

static void reset_reader(void) {
    offset = available = 0;
}

static int next_byte(FILE *file) {
    if (file == stdin) return fgetc(file);
    if (offset == available) {
        offset = 0;
        available = fread(bytes, 1, sizeof bytes, file);
        if (!available) return EOF;
    }
    return bytes[offset++];
}
#endif
