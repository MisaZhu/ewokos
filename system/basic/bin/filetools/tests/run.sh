#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/ewoksys" "$work/src/sub" "$work/.hidden"
cat > "$work/ewoksys/session.h" <<'HEADER'
#define FS_FULL_NAME_MAX 512
#define FS_NODE_NAME_MAX 256
#define SESSION_USER_MAX 32
#define SESSION_GROUP_MAX 32
typedef struct { char user[32]; } session_info_t;
typedef struct { char group[32]; } session_group_t;
#define session_get_by_uid(u,s) (-1)
#define session_get_group_by_gid(g,s) (-1)
HEADER
cc() { "${CC:-clang}" -Wall -Werror -Wno-unused-function -fsanitize=address,undefined "$@"; }
cc -I"$work" ../ls/ls.c -o "$work/ls"
cc -DSEARCH_NAMES=1 search.c -o "$work/fd"
cc -DSEARCH_NAMES=0 search.c -o "$work/rg"
cc bat.c -o "$work/bat"
cc tldr.c -o "$work/tldr"
cd "$work"
for name in lsa lt lta eza; do ln -s ls "$name"; done
printf 'int main() {\n  return 0;\n}' >src/main.c
printf 'Controller\n' >.hidden/person.rb
touch src/sub/deep
ln -s .. src/loop
test "$(./fd person.rb . -H)" = ".hidden/person.rb"
test -z "$(./fd person.rb)"
test "$(./rg -in '^INT' src)" = 'src/main.c:1:int main() {'
test "$(./rg Controller . -H -l)" = '.hidden/person.rb'
./rg missing src && exit 1 || test "$?" = 1
./rg '[' src 2>/dev/null && exit 1 || test "$?" = 2
test "$(./bat -n src/main.c | tail -1)" = '    3 | }'
./bat --color=always src/main.c | grep -F "$(printf '\033[35mint')"
./tldr tar | grep -F 'tar -cf'
./tldr --list | tail -n +3 >pages
test "$(sort -u pages | wc -l)" -ge 40
while read -r name; do
    example=$name
    test "$name" != zoxide || example=cd
    ./tldr "$name" | grep -Eq "(^  |[|] )$example( |$)"
done <pages
./tldr shell | grep -F 'wc -c < greeting.txt'
./tldr dump | grep -F 'dump < image.png'
./tldr unknown 2>/dev/null && exit 1 || test "$?" = 1
./lt >tree
grep main.c tree
if grep -E 'deep|person.rb' tree; then exit 1; fi
./lta | grep person.rb
./lsa | grep .hidden
./eza --icons src | grep -F '[+] sub'
test "$(./ls -1 src/main.c)" = main.c
echo PASS
