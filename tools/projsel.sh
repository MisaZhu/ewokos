#!/bin/bash
# Interactive project selector for a bare `make projs` (no project goals).
# Usage: projsel.sh [-1] [-t TITLE] [-d DEFAULT] [-r DIR] [-s FILE] [-D DEPS] <name> ...
#   -1          single-select mode: enter/space picks the cursor row (used
#               by tools/projmenu.sh for the ARCH and HW menus)
#   -t TITLE    box title (default "Select projects to build:")
#   -d DEFAULT  start the cursor on this name if present
#   -r DIR      projects root: append a short description to each row,
#               taken from the H1 subtitle ("# name — description") of
#               DIR/<name>/README.md, truncated to 64 characters
#   -s FILE     remember the selection: preselect the names saved in FILE
#               on startup, and overwrite FILE with the confirmed selection
#               on enter (multi-select only; cancel leaves FILE untouched)
#   -D DEPS     dependency edges as "name:dep,dep name:dep ..." (the output
#               of `make -C projects list_deps`); multi-select only.  Picking
#               a project also selects everything it depends on, transitively
#               -- the same projects make would build first anyway.  Those
#               rows show as [+] and follow their dependents: they drop out
#               again once nothing selected needs them, and cannot be cleared
#               while something does.  Names not in the list are ignored.
#
# Prints the chosen names (dependencies included) as ONE space-separated line
# on stdout; all drawing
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
descroot=""
savefile=""
depspec=""
while [ $# -gt 0 ]; do
    case "$1" in
        -1) single=1; shift ;;
        -t) title="$2"; shift 2 ;;
        -d) default="$2"; shift 2 ;;
        -r) descroot="$2"; shift 2 ;;
        -s) savefile="$2"; shift 2 ;;
        -D) depspec="$2"; shift 2 ;;
        --) shift; break ;;
        -*) echo "projsel: unknown option $1" >&2; exit 2 ;;
        *) break ;;
    esac
done

if [ $# -lt 1 ]; then
    echo "usage: projsel.sh [-1] [-t TITLE] [-d DEFAULT] [-r DIR] [-s FILE] [-D DEPS] <name> ..." >&2
    exit 2
fi

names=("$@")
count=$#

# Display labels: name + optional README-derived description. Only the
# names are ever printed on stdout; descriptions are decoration.
labels=()
i=0
while [ $i -lt $count ]; do
    d=""
    if [ -n "$descroot" ] && [ -f "$descroot/${names[$i]}/README.md" ]; then
        # H1 subtitle: "# <name> — <description>" (em dash separator)
        line=$(head -1 "$descroot/${names[$i]}/README.md")
        line=${line#\# }
        line=${line#"${names[$i]}"}
        while [ "${line:0:1}" = " " ]; do line=${line:1}; done
        line=${line#—}
        while [ "${line:0:1}" = " " ]; do line=${line:1}; done
        d=${line:0:64}
    fi
    if [ -n "$d" ]; then
        labels[$i]="${names[$i]}  $d"
    else
        labels[$i]="${names[$i]}"
    fi
    i=$((i + 1))
done

# man[] holds the rows the user picked; sel[] is what will be built:
# 0 = no, 1 = picked, 2 = pulled in as a dependency of a picked row.
# depidx[i] lists the indexes of names[i]'s direct dependencies (-D).
man=()
sel=()
depidx=()
i=0
while [ $i -lt $count ]; do
    man[$i]=0          # default: nothing selected; pick with space or a
    sel[$i]=0
    depidx[$i]=""
    i=$((i + 1))
done

# index of name $1 in names[] -> $found (-1 when absent)
index_of() {
    found=-1
    local a=0
    while [ $a -lt $count ]; do
        if [ "${names[$a]}" = "$1" ]; then found=$a; return; fi
        a=$((a + 1))
    done
}

if [ $single -eq 0 ]; then
    for tok in $depspec; do
        case "$tok" in *:*) ;; *) continue ;; esac
        index_of "${tok%%:*}"
        [ $found -lt 0 ] && continue
        di=$found
        deplist=${tok#*:}
        for dn in ${deplist//,/ }; do
            index_of "$dn"
            [ $found -lt 0 ] || [ $found -eq $di ] && continue
            depidx[$di]="${depidx[$di]} $found"
        done
    done
fi

# sel[] = man[] plus the transitive dependencies of every selected row
resolve() {
    local a b changed
    a=0
    while [ $a -lt $count ]; do sel[$a]=${man[$a]}; a=$((a + 1)); done
    changed=1
    while [ $changed -eq 1 ]; do
        changed=0
        a=0
        while [ $a -lt $count ]; do
            if [ ${sel[$a]} -ne 0 ]; then
                for b in ${depidx[$a]}; do
                    if [ ${sel[$b]} -eq 0 ]; then sel[$b]=2; changed=1; fi
                done
            fi
            a=$((a + 1))
        done
    done
}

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

# -s FILE: restore the last confirmed selection (multi-select only).
# Saved names no longer in the list are silently ignored.
if [ $single -eq 0 ] && [ -n "$savefile" ] && [ -f "$savefile" ]; then
    saved=$(tr '\n' ' ' < "$savefile" 2>/dev/null)
    restored=0
    i=0
    while [ $i -lt $count ]; do
        case " $saved " in
            *" ${names[$i]} "*) man[$i]=1; restored=1 ;;
        esac
        i=$((i + 1))
    done
    resolve
    [ $restored -eq 1 ] && msg="(last selection restored)"
fi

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
        nauto=0
        idx=0
        while [ $idx -lt $count ]; do
            [ ${sel[$idx]} -ne 0 ] && nsel=$((nsel + 1))
            [ ${sel[$idx]} -eq 2 ] && nauto=$((nauto + 1))
            idx=$((idx + 1))
        done
        status="$nsel/$count selected"
        [ $nauto -gt 0 ] && status="$status, $nauto as dependency [+]"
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
        [ ${#labels[$idx]} -gt $((maxw - pad)) ] && maxw=$((${#labels[$idx]} + pad))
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
    # Decode only the fixed escapes so printf can write the frame literally.
    frame=$'\033[2K┌─'"$title""$tfill"$'┐\r\n'
    idx=$top
    while [ $idx -lt $((top + nshown)) ]; do
        if [ $single -eq 1 ]; then
            if [ $idx -eq $cur ]; then content=" > ${labels[$idx]}"; else content="   ${labels[$idx]}"; fi
        else
            case ${sel[$idx]} in 1) mark='x' ;; 2) mark='+' ;; *) mark=' ' ;; esac
            if [ $idx -eq $cur ]; then
                content=" > [$mark] ${labels[$idx]}"
            else
                content="   [$mark] ${labels[$idx]}"
            fi
        fi
        content=${content:0:$maxw}
        printf -v padded '%-*s' "$maxw" "$content"
        # the cursor row is highlighted in reverse video, borders stay normal
        if [ $idx -eq $cur ]; then
            frame="$frame"$'\033[2K│\033[7m '"$padded"$' \033[0m│\r\n'
        else
            frame="$frame"$'\033[2K│ '"$padded"$' │\r\n'
        fi
        idx=$((idx + 1))
    done
    # divider separates the scrollable list from the fixed hint section
    frame="$frame"$'\033[2K├'"$fill"$'┤\r\n'
    # bottom hint + status stay normal video
    content=${footer:0:$maxw}
    printf -v padded '%-*s' "$maxw" "$content"
    frame="$frame"$'\033[2K│ '"$padded"$' │\r\n'
    content=${status:0:$maxw}
    printf -v padded '%-*s' "$maxw" "$content"
    # the nothing-selected warning is highlighted (bold/bright); escapes are
    # spliced into the already-padded text so width math stays escape-free
    if [ $warn -eq 1 ] && [ -n "$msg" ]; then
        repl=$'\033[1m'"$msg"$'\033[0m'
        padded=${padded/"$msg"/"$repl"}
    fi
    frame="$frame"$'\033[2K│ '"$padded"$' │\r\n'
    frame="$frame"$'\033[2K└'"$fill"'┘'
    printf '%s' "$frame" >&3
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
            prev=("${sel[@]}")
            if [ ${man[$cur]} -eq 1 ]; then man[$cur]=0; else man[$cur]=1; fi
            resolve
            # say what the dependency edges did to the other rows
            added=""
            dropped=""
            needed=""
            i=0
            while [ $i -lt $count ]; do
                if [ $i -ne $cur ]; then
                    [ ${sel[$i]} -ne 0 ] && [ ${prev[$i]} -eq 0 ] && added="$added ${names[$i]}"
                    [ ${sel[$i]} -eq 0 ] && [ ${prev[$i]} -ne 0 ] && dropped="$dropped ${names[$i]}"
                    if [ ${sel[$i]} -ne 0 ]; then
                        case " ${depidx[$i]} " in *" $cur "*) needed="$needed ${names[$i]}" ;; esac
                    fi
                fi
                i=$((i + 1))
            done
            msg=""
            if [ ${man[$cur]} -eq 1 ]; then
                [ -n "$added" ] && msg="(+$added: needed by ${names[$cur]})"
            elif [ ${sel[$cur]} -ne 0 ]; then
                msg="(${names[$cur]} stays: needed by${needed})"
            elif [ -n "$dropped" ]; then
                msg="(-$dropped: no longer needed)"
            fi
            warn=0
            ;;
        a)
            [ $single -eq 1 ] && continue
            i=0
            while [ $i -lt $count ]; do man[$i]=1; i=$((i + 1)); done
            resolve
            msg="(all)"
            warn=0
            ;;
        n)
            [ $single -eq 1 ] && continue
            i=0
            while [ $i -lt $count ]; do man[$i]=0; i=$((i + 1)); done
            resolve
            msg="(none)"
            warn=0
            ;;
        i)
            [ $single -eq 1 ] && continue
            i=0
            while [ $i -lt $count ]; do
                if [ ${sel[$i]} -ne 0 ]; then man[$i]=0; else man[$i]=1; fi
                i=$((i + 1))
            done
            resolve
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
            picked=""
            i=0
            while [ $i -lt $count ]; do
                [ ${sel[$i]} -ne 0 ] && out="$out ${names[$i]}"
                [ ${man[$i]} -eq 1 ] && picked="$picked ${names[$i]}"
                i=$((i + 1))
            done
            if [ -n "$out" ]; then
                # persist the confirmed selection for the next run (-s);
                # a read-only cache location must not fail the build.  Only
                # the picked rows are saved: their dependencies are derived
                # again on restore, so they keep following the edges.
                if [ -n "$savefile" ]; then
                    mkdir -p "$(dirname "$savefile")" 2>/dev/null
                    printf '%s\n' "${picked# }" > "$savefile" 2>/dev/null
                fi
                echo "${out# }"
                exit 0
            fi
            msg="nothing selected - space toggles, a selects all"
            warn=1
            ;;
    esac
done