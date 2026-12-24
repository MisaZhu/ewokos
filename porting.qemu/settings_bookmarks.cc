// Temporary test image only. Verify migration and recovery against real guest VFS.
#include "Bookmarks.h"
#include <stdio.h>

#define CHECK(test) do { if (!(test)) { printf("BOOKMARK_FAIL %d\n", __LINE__); return 1; } } while (0)

int main() {
    int tty = open("/dev/tty0", O_RDWR);
    if (tty < 0) return 1;
    dup2(tty, 1);
    if (tty != 1) close(tty);
    setbuf(stdout, nullptr);
    session_info_t user = {};
    CHECK(!session_get_by_uid(getuid(), &user) && !strcmp(user.home, "/home/misa"));
    CHECK(!access("/home/misa/.bookmark-fixture", F_OK));
    unlink("/home/misa/.bookmark-fixture");
    Bookmarks a;
    a.load();
    CHECK(a.names.size() == 3 && a.contains("Studio 5G") && a.contains("咖啡厅") &&
          a.contains("a\"b\\c"));
    CHECK(a.change("extra", true));
    Bookmarks b;
    b.load();
    CHECK(b.names.size() == 4 && b.contains("extra"));
    CHECK(b.change("extra2", true));

    // Simulate power loss while replacing the second generation.
    int fd = open("/home/misa/.settings-wifi-0", O_WRONLY | O_TRUNC);
    CHECK(fd >= 0 && write(fd, "abc", 3) == 3 && !close(fd));
    Bookmarks c;
    c.load();
    CHECK(c.names.size() == 4 && !c.contains("extra2") && c.contains("extra"));

    // An empty native list must override the nonempty NSH snapshot.
    const auto names = c.names;
    for (const auto& n : names) CHECK(c.change(n, false));
    Bookmarks d;
    d.load();
    CHECK(d.names.empty());
    printf("BOOKMARK_PASS\n");
    return 0;
}
