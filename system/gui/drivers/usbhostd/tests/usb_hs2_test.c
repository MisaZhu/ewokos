#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { BLOCK, ZOMBIE };
typedef struct { int uid, state; } procinfo_t;
static procinfo_t caller;
static int lookups, calls, mode, bytes;
static int proc_getpid(int from_pid) {
    assert(from_pid >= 0);
    return from_pid == 7 ? 3 : from_pid;
}
static int proc_info(int pid, procinfo_t* p) {
    ++lookups;
    if (pid != 3) return -1;
    *p = caller;
    return 0;
}
#include "../usb_hs2.h"

static int mock_hs2(char* buf, int size, int recover) {
    ++calls;
    assert(size == 1024);
    mode = recover;
    memset(buf, 'X', size);
    return bytes;
}

static void expect(char* result, const char* text) {
    assert(result && strstr(result, text));
    free(result);
}

int main(void) {
    assert(!usb_hs2_command(7, 1, "ports", mock_hs2));
    assert(!usb_hs2_command(7, 1, "hs2-recover-more", mock_hs2));
    expect(usb_hs2_command(-1, 1, "hs2", mock_hs2), "denied");
    assert(!lookups);
    expect(usb_hs2_command(9, 1, "hs2", mock_hs2), "denied");
    for (int i = 0; i < 2; ++i) {
        const char* cmd = i ? "hs2-recover" : "hs2";
        caller = (procinfo_t){100, BLOCK};
        expect(usb_hs2_command(7, 1, cmd, mock_hs2), "denied");
        caller.uid = -1;
        expect(usb_hs2_command(7, 1, cmd, mock_hs2), "denied");
        caller = (procinfo_t){0, ZOMBIE};
        expect(usb_hs2_command(7, 1, cmd, mock_hs2), "denied");
        caller.state = BLOCK;
        expect(usb_hs2_command(7, 2, cmd, mock_hs2), "unexpected");
        expect(usb_hs2_command(7, 1, cmd, NULL), "unsupported");
        assert(calls == 2*i);
        for (int uid = 0; uid <= 1; ++uid) {
            caller.uid = uid;
            bytes = uid ? 1024 : 3;
            char* out = usb_hs2_command(7, 1, cmd, mock_hs2);
            assert(out && strlen(out) == (size_t)bytes && mode == i);
            free(out);
        }
        assert(calls == 2*i + 2);
    }
    assert(!usb_hs2_command(7, 1, "hs2-init-extra", mock_hs2));
    expect(usb_hs2_command(-1, 1, "hs2-init", mock_hs2), "denied");
    expect(usb_hs2_command(9, 1, "hs2-init", mock_hs2), "denied");
    caller = (procinfo_t){0, ZOMBIE};
    expect(usb_hs2_command(7, 1, "hs2-init", mock_hs2), "denied");
    caller.state = BLOCK;
    for (int uid = -1; uid <= 100; ++uid) {
        caller.uid = uid;
        if (uid != 0)
            expect(usb_hs2_command(7, 1, "hs2-init", mock_hs2), "root required");
    }
    caller.uid = 0;
    expect(usb_hs2_command(7, 0, "hs2-init", mock_hs2), "unexpected");
    expect(usb_hs2_command(7, 2, "hs2-init", mock_hs2), "unexpected");
    expect(usb_hs2_command(7, 1, "hs2-init", NULL), "unsupported");
    assert(calls == 4);
    bytes = 4;
    char* out = usb_hs2_command(7, 1, "hs2-init", mock_hs2);
    assert(out && strlen(out) == 4 && mode == 2 && calls == 5);
    free(out);
    int invalid[] = {-1, 0, 1025};
    for (unsigned i = 0; i < sizeof(invalid)/sizeof(invalid[0]); ++i) {
        bytes = invalid[i];
        expect(usb_hs2_command(7, 1, "hs2", mock_hs2), "failed");
    }
    puts("USB HS2 command access, mode and bounds passed");
}
