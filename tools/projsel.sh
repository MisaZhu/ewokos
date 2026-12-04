#!/bin/bash
# Interactive project selector for a bare `make projs` (no project goals).
# Usage: projsel.sh [-1] [-t TITLE] [-d DEFAULT] <name> [<name> ...]
#   -1          single-select mode: enter/space picks the cursor row (used
#               by tools/projmenu.sh for the ARCH and HW menus)
#   -t TITLE    box title (default "Select projects to build:")
#   -d DEFAULT  start the cursor on this name if present
#
# Prints the chosen names as ONE space-separated line on stdout; all drawing
# and keyboard input go through /dev/tty so stdout stays clean for the make
# recipe that captures it (system/platform/make.inc).  Cancel (q/Esc/Ctrl-C)
# exits 3 with no output so the recipe stops cleanly (not a make error).
# Confirming needs >=1 selected project: an empty goal list would silently
# mean "build all" to projects/Makefile.
#
# Keys: up/k down/j move | PgUp/PgDn page | g/G first/last | space toggle
#       a select all | n select none | i invert | enter confirm
#       q/Esc/Ctrl-C cancel
# The list scrolls with the cursor; the box adapts to the tty size on every
# redraw (live resize included).
# `make projs PROJS_NOSEL=1` skips this menu and builds everything.
#
# Plain bash + stty + ANSI escapes (no curses/python dependency); compatible
# with the stock macOS bash 3.2 as well as Linux bash.

set -u

single=0
title="Select projects to build:"
default=""
while [ $# -gt 0 ]; do
    case "$1" in
        -1) single=1; shift ;;
        -t) title="$2"; shift 2 ;;
        -d) default="$2"; shift 2 ;;
        --) shift; break ;;
        -*) echo "projsel: unknown option $1" >&2; exit 2 ;;
        *) break ;;
    esac
done

if [ $# -lt 1 ]; then
    echo "usage: projsel.sh [-1] [-t TITLE] [-d DEFAULT] <name> ..." >&2
    exit 2
fi

names=("$@")
count=$#
sel=()
i=0
while [ $i -lt $count ]; do
    sel[$i]=0          # default: nothing selected; pick with space or a
    i=$((i + 1))
done
cur=0
if [ -n "$default" ]; then
    i=0
    while [ $i -lt $count ]; do
        [ "${names[$i]}" = "$default" ] && cur=$i
        i=$((i + 1))
    done
fi
top=0
msg=""
warn=0
drawn=0

if ! exec 3<>/dev/tty; then
    echo "projsel: no controlling tty; use 'make projs PROJS_NOSEL=1' to build all" >&2
    exit 2
fi

saved_stty=$(stty -g <&3)
size=$(stty size <&3 2>/dev/null)
rows=${size%% *}
cols=${size##* }
case "$rows" in ''|*[!0-9]*) rows=24 ;; esac
case "$cols" in ''|*[!0-9]*) cols=80 ;; esac

cleanup() {
    # wipe the menu so the build output starts on a clean screen; ESC[J
    # erases below the cursor WITHOUT scrolling (writing \r\n past the
    # bottom of a shrunken tty would scroll the frame off-screen)
    if [ "$drawn" -gt 0 ]; then
        printf '\033[%dA\r\033[J' $((drawn - 1)) >&3
    fi
    stty "$saved_stty" <&3
    printf '\033[?25h' >&3
}
trap 'exit 3' INT TERM
trap cleanup EXIT

stty raw -echo -icanon min 1 time 0 <&3
printf '\033[?25l' >&3

draw() {
    # re-query the tty size every draw so a live resize is picked up
    size=$(stty size <&3 2>/dev/null)
    rows=${size%% *}
    cols=${size##* }
    case "$rows" in ''|*[!0-9]*) rows=24 ;; esac
    case "$cols" in ''|*[!0-9]*) cols=80 ;; esac

    win=$((rows - 5))                 # 2 borders + divider + footer + status
    [ $win -lt 1 ] && win=1
    [ $cur -lt $top ] && top=$cur
    [ $cur -ge $((top + win)) ] && top=$((cur - win + 1))
    nshown=$((count - top))
    [ $nshown -gt $win ] && nshown=$win

    if [ "$drawn" -gt 0 ]; then
        # the frame's last line has no trailing newline: cursor sits on it,
        # so climb drawn-1 rows back to the frame start
        printf '\033[%dA\r' $((drawn - 1)) >&3
    fi

    if [ $single -eq 1 ]; then
        footer="'enter' select, 'q' cancel"
        status=""
        [ $count -gt $win ] && status="($((top + 1))-$((top + nshown)))"
        status="$status  $msg"
    else
        footer="'space' toggle  'a' all, 'n' none, 'i' invert, 'enter' build, 'q' cancel"
        nsel=0
        idx=0
        while [ $idx -lt $count ]; do
            [ ${sel[$idx]} -eq 1 ] && nsel=$((nsel + 1))
            idx=$((idx + 1))
        done
        status="$nsel/$count selected"
        # visible-range indicator whenever the list overflows the window
        [ $count -gt $win ] && status="$status  ($((top + 1))-$((top + nshown)))"
        status="$status  $msg"
    fi

    # box width follows the widest row, capped to the terminal; multi rows
    # carry a "[x] " checkbox (name+7), single rows just the cursor (name+4)
    if [ $single -eq 1 ]; then pad=4; else pad=7; fi
    maxw=${#footer}
    [ ${#status} -gt $maxw ] && maxw=${#status}
    [ ${#title} -gt $maxw ] && maxw=${#title}
    idx=$top
    while [ $idx -lt $count ] && [ $idx -lt $((top + win)) ]; do
        [ ${#names[$idx]} -gt $((maxw - pad)) ] && maxw=$((${#names[$idx]} + pad))
        idx=$((idx + 1))
    done
    [ $maxw -gt $((cols - 4)) ] && maxw=$((cols - 4))
    [ $maxw -lt 1 ] && maxw=1

    printf -v fill '%*s' $((maxw + 2)) ''
    fill=${fill// /─}
    title=${title:0:$((maxw + 1))}
    tfilln=$((maxw + 1 - ${#title}))
    [ $tfilln -lt 0 ] && tfilln=0
    printf -v tfill '%*s' "$tfilln" ''
    tfill=${tfill// /─}

    # raw mode disables ONLCR: a bare \n would drop a line WITHOUT returning
    # to column 0 (staircase menu), so every line ends with an explicit \r\n
    frame='\033[2K┌─'"$title""$tfill"'┐\r\n'
    idx=$top
    while [ $idx -lt $((top + nshown)) ]; do
        if [ $single -eq 1 ]; then
            if [ $idx -eq $cur ]; then content=" > ${names[$idx]}"; else content="   ${names[$idx]}"; fi
        else
            if [ ${sel[$idx]} -eq 1 ]; then mark='x'; else mark=' '; fi
            if [ $idx -eq $cur ]; then
                content=" > [$mark] ${names[$idx]}"
            else
                content="   [$mark] ${names[$idx]}"
            fi
        fi
        content=${content:0:$maxw}
        printf -v padded '%-*s' "$maxw" "$content"
        # the cursor row is highlighted in reverse video, borders stay normal
        if [ $idx -eq $cur ]; then
            frame="$frame"'\033[2K│\033[7m '"$padded"' \033[0m│\r\n'
        else
            frame="$frame"'\033[2K│ '"$padded"' │\r\n'
        fi
        idx=$((idx + 1))
    done
    # divider separates the scrollable list from the fixed hint section
    frame="$frame"'\033[2K├'"$fill"'┤\r\n'
    # bottom hint + status stay normal video
    content=${footer:0:$maxw}
    printf -v padded '%-*s' "$maxw" "$content"
    frame="$frame"'\033[2K│ '"$padded"' │\r\n'
    content=${status:0:$maxw}
    printf -v padded '%-*s' "$maxw" "$content"
    # the nothing-selected warning is highlighted (bold/bright); escapes are
    # spliced into the already-padded text so width math stays escape-free
    if [ $warn -eq 1 ] && [ -n "$msg" ]; then
        repl=$'\033[1m'"$msg"$'\033[0m'
        padded=${padded/"$msg"/"$repl"}
    fi
    frame="$frame"'\033[2K│ '"$padded"' │\r\n'
    frame="$frame"'\033[2K└'"$fill"'┘'
    printf "$frame" >&3
    # erase whatever the previous (possibly taller) frame left below; ESC[J
    # never scrolls, so a tty shrink cannot push the title off-screen
    printf '\033[J' >&3
    drawn=$((nshown + 5))
}

while :; do
    draw
    IFS= read -rsn1 key <&3 || exit 1
    if [ "$key" = $'\033' ]; then
        # arrows arrive as ESC [ A/B, PgUp/PgDn as ESC [ 5~/6~;
        # a lone Esc (nothing follows) cancels
        if IFS= read -rsn1 -t 1 k2 <&3 && [ "$k2" = '[' ]; then
            k3=''
            IFS= read -rsn1 -t 1 k3 <&3
            case "$k3" in
                A) key=k ;;
                B) key=j ;;
                5|6)
                    k4=''
                    IFS= read -rsn1 -t 1 k4 <&3
                    key=''
                    if [ "$k4" = '~' ]; then
                        if [ "$k3" = 5 ]; then key=$'\001'; else key=$'\002'; fi
                    fi
                    ;;
                *) key='' ;;
            esac
        else
            key=q
        fi
    fi
    case "$key" in
        j) [ $cur -lt $((count - 1)) ] && cur=$((cur + 1)) ;;
        k) [ $cur -gt 0 ] && cur=$((cur - 1)) ;;
        g) cur=0 ;;
        G) cur=$((count - 1)) ;;
        $'\001') cur=$((cur - win)); [ $cur -lt 0 ] && cur=0 ;;
        $'\002') cur=$((cur + win)); [ $cur -ge $count ] && cur=$((count - 1)) ;;
        ' ')
            if [ $single -eq 1 ]; then
                echo "${names[$cur]}"
                exit 0
            fi
            if [ ${sel[$cur]} -eq 1 ]; then sel[$cur]=0; else sel[$cur]=1; fi
            msg=""
            warn=0
            ;;
        a)
            [ $single -eq 1 ] && continue
            i=0
            while [ $i -lt $count ]; do sel[$i]=1; i=$((i + 1)); done
            msg="(all)"
            warn=0
            ;;
        n)
            [ $single -eq 1 ] && continue
            i=0
            while [ $i -lt $count ]; do sel[$i]=0; i=$((i + 1)); done
            msg="(none)"
            warn=0
            ;;
        i)
            [ $single -eq 1 ] && continue
            i=0
            while [ $i -lt $count ]; do
                if [ ${sel[$i]} -eq 1 ]; then sel[$i]=0; else sel[$i]=1; fi
                i=$((i + 1))
            done
            msg="(inverted)"
            warn=0
            ;;
        q|$'\003')
            printf '\rprojsel: cancelled\n' >&2
            exit 3
            ;;
        ''|$'\r'|$'\n')
            if [ $single -eq 1 ]; then
                echo "${names[$cur]}"
                exit 0
            fi
            out=""
            i=0
            while [ $i -lt $count ]; do
                [ ${sel[$i]} -eq 1 ] && out="$out ${names[$i]}"
                i=$((i + 1))
            done
            if [ -n "$out" ]; then
                echo "${out# }"
                exit 0
            fi
            msg="nothing selected - space toggles, a selects all"
            warn=1
            ;;
    esac
done