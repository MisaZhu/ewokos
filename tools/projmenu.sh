#!/bin/bash
# ARCH -> HW -> projects menu chain for a bare `make` in projects/.
# Usage: projmenu.sh <ewokos-root> [ARCH=<arch>] [HW=<hw>]
#
# Runs three boxed menus via tools/projsel.sh (UI on /dev/tty):
#   1. ARCH  -- single-select over system/platform/*/make.rule arches
#   2. HW    -- single-select over machines declaring that ARCH
#               (hardwares/*/system/make.inc + porting.qemu for virt)
#   3. projects -- the usual multi-select checkbox menu (list_dirs)
# An ARCH=/HW= argument skips the corresponding menu (HW= also implies
# the machine's ARCH when ARCH= is absent).
#
# Prints ONE eval-able line on stdout:
#   ARCH=<arch> HW=<hw> MACHINE="<machine system dir>" PROJS="<names>"
# The caller forwards to `make -C $MACHINE projs $PROJS` so capability
# flags (PGL_G3D, BSP_LFLAGS) come from the machine entry point.
# Cancel (q/Esc/Ctrl-C) in ANY menu exits 3 with no output.
#
# Plain bash + stty + ANSI (via projsel.sh); stock macOS bash 3.2 compatible.

set -u

if [ $# -lt 1 ]; then
    echo "usage: projmenu.sh <ewokos-root> [ARCH=<arch>] [HW=<hw>]" >&2
    exit 2
fi
root=$1
shift

SEL="$(dirname "$0")/projsel.sh"

arch=""
hw=""
for arg in "$@"; do
    case "$arg" in
        ARCH=*) arch=${arg#ARCH=} ;;
        HW=*)   hw=${arg#HW=} ;;
        *) echo "projmenu: unknown argument $arg" >&2; exit 2 ;;
    esac
done

# machine table: "arch hw system-dir" lines.  hardwares first so a HW name
# declared by both a real machine and porting.qemu keeps the real machine.
entries=()
for mk in "$root"/hardwares/*/system/make.inc "$root"/hardwares/*/*/system/make.inc "$root"/hardwares/*/*/skus/*/make.inc; do
    [ -f "$mk" ] || continue
    m_hw=$(sed -n 's/^export HW=//p' "$mk" | head -1)
    m_arch=$(sed -n 's/^export ARCH=//p' "$mk" | head -1)
    if [ -n "$m_hw" ] && [ -n "$m_arch" ]; then
        entries+=("$m_arch $m_hw $(dirname "$mk")")
    fi
done
# porting.qemu exports HW=virt and defaults ARCH=aarch64 (arm supported too)
if [ -f "$root/porting.qemu/system/Makefile" ]; then
    entries+=("aarch64 virt $root/porting.qemu/system")
    entries+=("arm virt $root/porting.qemu/system")
fi
if [ ${#entries[@]} -eq 0 ]; then
    echo "projmenu: no machines found under $root" >&2
    exit 2
fi

# HW= given without ARCH=: take the machine's own ARCH
if [ -n "$hw" ] && [ -z "$arch" ]; then
    arch=$(printf '%s\n' "${entries[@]}" | awk -v h="$hw" '$2==h {print $1; exit}')
    if [ -z "$arch" ]; then
        echo "projmenu: unknown HW '$hw'" >&2
        exit 2
    fi
fi

# 1. ARCH menu
if [ -z "$arch" ]; then
    arches=$(cd "$root/system/platform" && for d in */; do [ -f "$d/make.rule" ] && echo "${d%/}"; done)
    arch=$(bash "$SEL" -1 -t "Select ARCH:" -d aarch64 $arches) || exit $?
fi

# 2. HW menu (machines declaring the chosen ARCH)
hw_list=$(printf '%s\n' "${entries[@]}" | awk -v a="$arch" '$1==a && !seen[$2]++ {print $2}' | sort)
if [ -z "$hw_list" ]; then
    echo "projmenu: no machine supports ARCH '$arch'" >&2
    exit 2
fi
if [ -z "$hw" ]; then
    hw=$(bash "$SEL" -1 -t "Select HW (ARCH=$arch):" -d virt $hw_list) || exit $?
fi
machine=$(printf '%s\n' "${entries[@]}" | awk -v a="$arch" -v h="$hw" '$1==a && $2==h {print $3; exit}')
if [ -z "$machine" ]; then
    echo "projmenu: HW '$hw' does not support ARCH '$arch'" >&2
    exit 2
fi

# 3. projects menu (same canonical list as the machine-side projs menu);
# -r decorates each row with the project's README H1 subtitle (<=64 chars),
# -s remembers the last confirmed selection in a per-user cache file
# (same path as the machine-side projs recipe in system/platform/make.inc),
# -D feeds it the projects/Makefile ordering edges (list_deps) so picking a
# project also selects the projects it depends on
dirs=$(make --no-print-directory -C "$root/projects" list_dirs)
deps=$(make --no-print-directory -C "$root/projects" list_deps 2>/dev/null)
projs=$(bash "$SEL" -r "$root/projects" -s "${XDG_CACHE_HOME:-$HOME/.cache}/ewokos/projs.last" -D "$deps" $dirs) || exit $?

echo "ARCH=$arch HW=$hw MACHINE=\"$machine\" PROJS=\"$projs\""