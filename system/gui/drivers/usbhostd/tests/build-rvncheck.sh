#!/bin/sh
# Build an unprivileged offline report replay using only local fixtures.
set -eu
out=${1:-"$PWD/rvncheck"}
cd "${RVN_TESTS:-$(dirname "$0")}"
sdk=${SDK:-../../../../build_aarch64/8gen3}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '/^#define KEY_MOD_LCTRL/,/^static int set_report_id/{ /^static int set_report_id/!p; }
        /^static int loop(/,/^}/p' ../../hid_keybd/hid_keybd.c > "$tmp/reader.h"
sed 's/^int main(void)/int report_suite_main(void)/; /^int report_suite_main(void)/,$s/^}$/    return 0; }/' keyboard_report_test.c > "$tmp/fixture.h"
sed 's/^int main(void)/int reader_suite_main(void)/; /^int reader_suite_main(void)/,$s/^}$/    return 0; }/' rvn_reader_test.c > "$tmp/reader.c"
cat > "$tmp/main.c" <<'C'
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#ifdef NDEBUG
#error Assertions must be active
#endif
int report_suite_main(void);
int reader_suite_main(void);
void __wrap___assert_func(const char *file, int line, const char *func, const char *expr) {
    printf("rvncheck FAIL %s:%d %s: %s\n",file,line,func,expr);
    fflush(stdout);
    exit(1);
}
int main(void) {
    if (report_suite_main() || reader_suite_main()) return 1;
    puts("rvncheck PASS (offline)");
    return 0;
}
C
for unit in main reader; do
    aarch64-none-elf-gcc -march=armv8-a -std=c99 -Wall -Wextra -Werror -O2 -fPIC \
        -mno-outline-atomics -D__ewokos__=1 -UNDEBUG -I. -I"$tmp" \
        -I../../../libs/hid/include -I../../../libs/usb/include -I"$sdk/include" \
        -c "$tmp/$unit.c" -o "$tmp/$unit.o"
done
aarch64-none-elf-nm -u "$tmp/reader.o" | grep -q ' U __assert_func$'
aarch64-none-elf-ld -Ttext=100 --wrap=__assert_func "$tmp/main.o" "$tmp/reader.o" \
    -L"$sdk/lib" -lhid --start-group -lewoksys -lc -lgloss -lopenlibm --end-group -o "$out"
