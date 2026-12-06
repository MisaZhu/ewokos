#!/bin/sh
set -eu
TEST_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TEST_OUT=$(mktemp -d "${TMPDIR:-/tmp}/ewok-grep-max-count.XXXXXX")
trap 'rm -rf "$TEST_OUT"' EXIT HUP INT TERM
export LC_ALL=C

# Pass a path to a prebuilt grep to run the same checks against it.
case ${1:-} in
    '')
        GREP_BIN=$TEST_OUT/grep
        "${CC:-cc}" -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
            "$TEST_DIR/../grep.c" -o "$GREP_BIN"
        ;;
    /*) GREP_BIN=$1 ;;
    *) GREP_BIN=$PWD/$1 ;;
esac

cd "$TEST_OUT"
printf 'before a\nhit a1 hit\nhit a2\nafter a\nhit a3\n' > a
printf 'hit b1\nhit b2\nafter b\n' > b
printf 'from the previous file\n' > miss
printf 'hit bin1\000hit bin2\nhit bin3\n' > binary
mkdir -p tree/sub
cp a tree/a
cp b tree/sub/b

run_grep() {
    expected_status=$1
    shift
    status=0
    "$GREP_BIN" "$@" > stdout 2> stderr || status=$?
    if [ "$status" -ne "$expected_status" ]; then
        cat stderr >&2
        printf 'grep %s returned %s (expected %s)\n' "$*" "$status" "$expected_status" >&2
        return 1
    fi
}

check() {
    run_grep "$@" </dev/null
    diff -u - stdout
    diff -u /dev/null stderr
}

check 0 -m 1 hit a b <<'EOF'
a:hit a1 hit
b:hit b1
EOF
check 0 --max-count=2 -c -A 1 hit a miss b <<'EOF'
a:2
miss:0
b:2
EOF
check 0 -v -m 1 hit a b <<'EOF'
a:before a
b:after b
EOF
check 0 -m -1 hit b <<'EOF'
hit b1
hit b2
EOF

check 1 -m 0 -c hit a binary missing </dev/null
check 1 --max-count=0 hit binary </dev/null
check 1 -m 0 -L hit a binary <<'EOF'
a
binary
EOF
{
    run_grep 1 -m 0 hit
    diff -u /dev/null stdout
    diff -u /dev/null stderr
    cat > remaining
} < a
diff -u a remaining

run_grep 0 -r -m 1 hit tree </dev/null
sort stdout > sorted
diff -u - sorted <<'EOF'
tree/a:hit a1 hit
tree/sub/b:hit b1
EOF
diff -u /dev/null stderr

check 0 -n -C 2 -m 1 hit a miss b <<'EOF'
a-1-before a
a:2:hit a1 hit
a-3-hit a2
a-4-after a
--
b:1:hit b1
b-2-hit b2
b-3-after b
EOF
check 0 -o -A 1 -m 1 hit a b <<'EOF'
a:hit
a:hit
--
b:hit
EOF
check 0 -o -v -n -A 2 -m 1 hit a <<'EOF'
2-hit
2-hit
3-hit
EOF
printf 'hit z1\000hit z2\000' > records
run_grep 0 -z -A 0 -m 1 hit records records </dev/null
printf 'records:hit z1\000--\nrecords:hit z1\000' > expected
cmp expected stdout
diff -u /dev/null stderr

{
    run_grep 0 -m 1 -A 2 hit
    diff -u - stdout <<'EOF'
hit a1 hit
hit a2
after a
EOF
    diff -u /dev/null stderr
    cat > remaining
} < a
diff -u - remaining <<'EOF'
hit a2
after a
hit a3
EOF

run_grep 0 -m 1 hit a binary </dev/null
diff -u - stdout <<'EOF'
a:hit a1 hit
EOF
printf 'grep: binary: binary file matches\n' > expected
diff -u expected stderr
run_grep 0 -A 1 -m 1 hit binary a </dev/null
diff -u - stdout <<'EOF'
--
a:hit a1 hit
a-hit a2
EOF
diff -u expected stderr
check 0 -c -m 2 hit binary a <<'EOF'
binary:2
a:2
EOF
check 0 -a -c -m 3 hit binary a <<'EOF'
binary:2
a:3
EOF
check 0 -I -c -m 2 hit binary a <<'EOF'
binary:0
a:2
EOF
{
    run_grep 0 -m 2 hit
    diff -u /dev/null stdout
    diff -u - stderr <<'EOF'
grep: (standard input): binary file matches
EOF
    cat > remaining
} < binary
diff -u - remaining <<'EOF'
hit bin3
EOF

# Match GNU grep 3.11's filename-only diagnostics with and without a limit.
check 0 -l hit binary <<'EOF'
binary
EOF
check 0 -L hit binary miss <<'EOF'
miss
EOF
check 0 -m 1 -l hit binary <<'EOF'
binary
EOF
check 0 -m 1 -L hit binary miss <<'EOF'
miss
EOF

# Filename modes leave a seekable input at the reader's offset.
for listing in -l -L; do
    {
        run_grep 0 -m 1 "$listing" hit
        diff -u /dev/null stderr
        cat > remaining
    } < a
    diff -u /dev/null remaining
done

printf 'grep max-count tests passed\n'
