/* Host test, compile this file by itself. */
#include <assert.h>
#include "../data.c"

int main(void) {
    counter base = {0};
    uint64_t rd = 0, wr = 0;
    assert(!rates(&base, (counter){8, 1, 1000, 2000}, &rd, &wr));
    assert(rates(&base, (counter){8, 250001, 2000, 2020}, &rd, &wr));
    assert(rd == 4000 && wr == 80);
    assert(!rates(&base, (counter){9, 500001, 9000, 3000}, &rd, &wr));
    assert(!rates(&base, (counter){9, 500001, 9001, 3200}, &rd, &wr));
    assert(!rates(&base, (counter){9, 600001, 0, 0}, &rd, &wr));
    assert(!rates(&base, (counter){9, 700001, UINT64_MAX, 1}, &rd, &wr));
    assert(!rates(&base, (counter){0}, &rd, &wr));
    assert(rd == 4000 && wr == 80);
    bt_proc p = {.pid = 42};
    char cmd[256] = "/bin/shell -c \033[H\n";
    command(&p, cmd, sizeof cmd);
    assert(!strcmp(p.name, "shell") && !strcmp(p.cmd, "/bin/shell -c ?[H?"));
    memset(cmd, 'a', sizeof cmd);
    command(&p, cmd, sizeof cmd);
    assert(strlen(p.name) == sizeof p.name-1 && strlen(p.cmd) == sizeof p.cmd-1);
    command(&p, "", 0);
    assert(!strcmp(p.name, "[42]"));
    puts("PASS btop rates, restart, invalid samples and process text");
}
