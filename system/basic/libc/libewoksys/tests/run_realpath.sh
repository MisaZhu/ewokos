#!/bin/sh
# Compile the libc implementation against a stand-in VFS on the host.
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d "${TMPDIR:-/tmp}/ewok-realpath.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
mkdir "$work/ewoksys"
cat > "$work/ewoksys/vfs.h" <<'HEADER'
#define FS_FULL_NAME_MAX 512
typedef struct { int unused; } fsinfo_t;
int vfs_get_by_name(const char *, fsinfo_t *);
HEADER
"${CC:-cc}" -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -I"$work" realpath.c -o "$work/test"
"$work/test"
