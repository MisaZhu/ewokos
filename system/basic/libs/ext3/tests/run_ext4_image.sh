#!/bin/sh
# Build a throw-away ext4 image, exercise the library (create/write/read/
# unlink/rmdir/extent-tree growth) and verify the result with e2fsck.
set -eu
TEST_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_DIR=$(CDPATH= cd -- "$TEST_DIR/../../../../.." && pwd)
TEST_OUT=$(mktemp -d "${TMPDIR:-/tmp}/ewok-ext4-image.XXXXXX")
trap 'rm -rf "$TEST_OUT"' EXIT HUP INT TERM
mkdir -p "$TEST_OUT/ewoksys"
cat > "$TEST_OUT/ewoksys/vfs.h" <<'VFS'
#include <stdint.h>
#define FS_FULL_NAME_MAX 512
const char* vfs_dir_name(const char*, char*, uint32_t);
const char* vfs_file_name(const char*, char*, uint32_t);
VFS
: > "$TEST_OUT/ewokos_config.h"
IMG="$TEST_OUT/ext4.img"
dd if=/dev/zero of="$IMG" bs=1048576 count=256 2>/dev/null
mke2fs -q -t ext4 -b 4096 -I 128 "$IMG"
"${CC:-cc}" -std=gnu99 -g -O1 -Wall -Wextra \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$TEST_OUT" -I"$TEST_DIR/../include" \
    -I"$REPO_DIR/system/basic/libs/sd/include" \
    -I"$REPO_DIR/system/basic/libc/libewoksys/ewoksys/include" \
    -DEXT3_SOURCE="\"${EXT3_SOURCE:-$TEST_DIR/../src/ext3fs.c}\"" \
    "$TEST_DIR/ext4_image_test.c" "$TEST_DIR/../src/jbd.c" \
    -lpthread -o "$TEST_OUT/ext4_image_test"
"$TEST_OUT/ext4_image_test" "$IMG"
e2fsck -fn "$IMG"
