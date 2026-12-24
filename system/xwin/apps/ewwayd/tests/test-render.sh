#!/bin/sh
# Run from a completed virt SDK. Temporary binaries never replace the staged
# compositor or the installed client library, including on build failure.
set -eu
tests=$(CDPATH= cd "$(dirname "$0")" && pwd)
repo=$(CDPATH= cd "$tests/../../../../.." && pwd)
sdk=${SDK:-"$repo/system/build_aarch64/virt"}
sdk=$(CDPATH= cd "$sdk" && pwd)
output=${1:?usage: test-render.sh /path/to/results [--hvf]}
shift
mkdir -p "$output"
output=$(CDPATH= cd "$output" && pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/ew-render.XXXXXX")
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/ewwayd" "$work/xapps"
cp "$tests"/../*.c "$tests"/../*.h "$tests"/../Makefile "$work/ewwayd/"
cp "$tests"/../../xapps/Pinyin.inc "$work/xapps/"
cd "$work/ewwayd"
cc -std=c99 -Wall -Werror "$tests/test_damage.c" -o "$work/test_damage"
"$work/test_damage"
aarch64-none-elf-gcc -std=c99 -D__ewokos__=1 -fPIC -O2 -mno-outline-atomics \
    -I"$sdk/include" -c "$tests/render-probe.c" "$tests/flush-fault.c"
aarch64-none-elf-ld -Ttext=100 render-probe.o -o "$work/probe" -L"$sdk/lib" \
    -lewwl -lsocket --start-group -lewoksys -lc -lgloss -lopenlibm --end-group
for mode in partial full fault; do
    full=no
    ld=aarch64-none-elf-ld
    option=
    case "$mode" in
        full) full=yes; option=--full ;;
        fault) ld="$ld --wrap=display_flush flush-fault.o"; option=--fault ;;
    esac
    make -B SYS_DIR="$repo/system" BUILD_DIR="$sdk" ARCH=aarch64 HW=virt \
        EW_P5_TRACE=yes EW_P5_FULL="$full" BSP_LFLAGS="-lbsp -larch_virt" LD_BIN="$ld" \
        TASK="$work/$mode" "$work/$mode" >"$output/$mode-build.log"
    python3 -B "$tests/test_render.py" "$work/probe" --compositor "$work/$mode" \
        --output "$output/$mode" $option "$@"
done
python3 -B "$tests/p5_report.py" "$output"/partial/serial.log "$output"/full/serial.log \
    "$output"/fault/serial.log --output "$output/report"
