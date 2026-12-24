#!/bin/sh
# Build an opt-in guest probe. No downloads or changes to the rootfs.
set -eu
tests=$(CDPATH= cd "$(dirname "$0")" && pwd)
repo=$(CDPATH= cd "$tests/../../../../.." && pwd)
sdk=${SDK:-"$repo/system/build_aarch64/virt"}
archives=${ARCHIVES:-/tmp}
target=${1:?usage: build-upstream.sh /path/to/waytest}
case "$target" in /*) ;; *) target=$PWD/$target ;; esac
sdk=$(CDPATH= cd "$sdk" && pwd)
archives=$(CDPATH= cd "$archives" && pwd)
test -f "$sdk/lib/libsocket.a" || { echo "Build virt X with WAYLAND=yes first" >&2; exit 1; }
work=$(mktemp -d "${TMPDIR:-/tmp}/ew-upstream.XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$archives"
shasum -a 256 -c <<'CHECKSUMS'
158ec49af498f2558c7fbf7e8b070d010d4e270cc6076003a18a6c813f87e244  ew-p2-wayland.tar.gz
d66c56ad259a82cf2a9dfc408b32bf5da52371500b84745f7fb8b645712df676  ew-p2-ffi.tar.gz
3df1107ecf8bfd6ee878aeca5d3b7afd81248a48031e14caf6ae01f14eebb50e  ew-p2-protocols.tar.xz
CHECKSUMS
for f in ew-p2-wayland.tar.gz ew-p2-ffi.tar.gz ew-p2-protocols.tar.xz; do
    tar xf "$f" -C "$work"
done
cd "$work"
src="$work/wayland-1.23.1/src"
ffi="$work/libffi-3.4.4/aarch64-none-elf"

# Native scanner. XML validation is optional in wayland-scanner.
sed -e 's/@WAYLAND_VERSION_MAJOR@/1/' -e 's/@WAYLAND_VERSION_MINOR@/23/' \
    -e 's/@WAYLAND_VERSION_MICRO@/1/' -e 's/@WAYLAND_VERSION@/1.23.1/' \
    "$src/wayland-version.h.in" > wayland-version.h
"${HOSTCC:-cc}" -O2 -I. -DHAVE_STRNDUP=1 "$src/scanner.c" "$src/wayland-util.c" -lexpat -o scanner
generate_protocol() {
    ./scanner client-header "$2" "$1-client-protocol.h"
    ./scanner public-code "$2" "$1-protocol.c"
}
generate_protocol wayland wayland-1.23.1/protocol/wayland.xml
generate_protocol xdg-shell wayland-protocols-1.44/stable/xdg-shell/xdg-shell.xml

# Do not link a host libffi. Incoming events call guest listeners via ffi_call.
(
    cd libffi-3.4.4
    ./configure --host=aarch64-none-elf --disable-shared --disable-docs \
        --disable-multi-os-directory CFLAGS="-O2 -fPIC -ffunction-sections -fdata-sections -mno-outline-atomics -I$sdk/include" \
        LDFLAGS=-nostdlib && make -j4
) >ffi.log 2>&1 || { tail -60 ffi.log >&2; exit 1; }

aarch64-none-elf-gcc -std=gnu11 -O2 -fPIC -mno-outline-atomics -D__ewokos__=1 \
    -include "$tests/ew-compat.h" -I. -I"$src" -I"$sdk/include" -I"$ffi/include" \
    -c "$src/wayland-client.c" "$src/connection.c" "$src/wayland-util.c" \
    wayland-protocol.c xdg-shell-protocol.c "$tests/ew-wayland-os.c" "$tests/upstream-client.c" "$tests/upstream-data.c"
aarch64-none-elf-ar rcs libwayland-client.a wayland-client.o connection.o wayland-util.o \
    wayland-protocol.o ew-wayland-os.o
aarch64-none-elf-ld -Ttext=100 upstream-client.o upstream-data.o xdg-shell-protocol.o libwayland-client.a \
    "$ffi/.libs/libffi.a" -L"$sdk/lib" -lsocket --start-group -lewoksys -lc -lgloss -lopenlibm --end-group \
    -o "$target"
echo "Built $target"
