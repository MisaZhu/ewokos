#!/bin/sh
# >1GiB file write/read regression on ext4 and ext3 images:
# catches extent start_hi truncation, BLOCK_UNINIT group exhaustion and
# 64-bit file size/offset handling, then verifies with e2fsck.
set -eu
TEST_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_DIR=$(CDPATH= cd -- "$TEST_DIR/../../../../.." && pwd)
TEST_OUT=$(mktemp -d "${TMPDIR:-/tmp}/ewok-bigfile.XXXXXX")
trap 'rm -rf "$TEST_OUT"' EXIT HUP INT TERM
mkdir -p "$TEST_OUT/ewoksys"
cat > "$TEST_OUT/ewoksys/vfs.h" <<'VFS'
#include <stdint.h>
#define FS_FULL_NAME_MAX 512
const char* vfs_dir_name(const char*, char*, uint32_t);
const char* vfs_file_name(const char*, char*, uint32_t);
VFS
: > "$TEST_OUT/ewokos_config.h"
"${CC:-cc}" -std=gnu99 -g -O1 -Wall -Wextra \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$TEST_OUT" -I"$TEST_DIR/../include" \
    -I"$REPO_DIR/system/basic/libs/sd/include" \
    -I"$REPO_DIR/system/basic/libc/libewoksys/ewoksys/include" \
    -DEXT3_SOURCE="\"${EXT3_SOURCE:-$TEST_DIR/../src/ext3fs.c}\"" \
    "$TEST_DIR/bigfile_test.c" "$TEST_DIR/../src/jbd.c" \
    -lpthread -o "$TEST_OUT/bigfile_test"
for fs in ext4 ext3; do
    IMG="$TEST_OUT/$fs.img"
    rm -f "$IMG"
    if command -v truncate >/dev/null 2>&1; then
        truncate -s 3G "$IMG"
    else
        dd if=/dev/zero of="$IMG" bs=1024 count=0 seek=3145728 2>/dev/null
    fi
    if [ "$fs" = ext4 ]; then
        mke2fs -q -t ext4 -b 4096 -I 128 "$IMG"
    else
        mke2fs -q -t ext3 -b 4096 -I 128 "$IMG"
    fi
    "$TEST_OUT/bigfile_test" "$IMG" 1200 32 | tail -3
    e2fsck -fn "$IMG"
done
