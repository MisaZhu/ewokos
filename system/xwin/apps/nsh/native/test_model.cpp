#include <cassert>
#include <cstring>
#include <cstdio>
#include "ui_model.h"
#include <ui.h>

static void reject(const char* data) {
    UiModel candidate;
    assert(!candidate.parse(data, strlen(data)));
}

int main(int argc, char** argv) {
    assert(argc == 2);
    UiModel live;
    assert(live.parse(nsh_ui, sizeof(nsh_ui) - 1));
    assert(strcmp(live.title, "Native counter") == 0);
    assert(live.count == 3 && live.nodes[0].parent == -1);
    assert(live.nodes[1].parent == 0 && live.nodes[2].parent == 0);
    char text[256];
    assert(live.render(1, text, sizeof(text)) && strcmp(text, "Count 0") == 0);
    assert(live.press(2));
    assert(live.render(1, text, sizeof(text)) && strcmp(text, "Count 1") == 0);

    // Feed the actual watch output to a second model, just as the host does.
    char bytes[65536];
    FILE* file = fopen(argv[1], "rb");
    assert(file);
    size_t size = fread(bytes, 1, sizeof(bytes), file);
    assert(feof(file));
    fclose(file);
    UiModel next;
    assert(next.parse(bytes, size, &live));
    assert(next.render(1, text, sizeof(text)) && strcmp(text, "Total 1") == 0);
    assert(next.press(2));
    assert(next.render(1, text, sizeof(text)) && strcmp(text, "Total 3") == 0);

    reject("NSH1\ttitle\nV\tcolumn\nT\t{unknown}\nE\nEND\n");
    reject("NSH1\ttitle\nV\tcolumn\nB\tAdd\tunknown\t1\nE\nEND\n");
    reject("NSH1\ttitle\nV\tcolumn\nE\n");
    reject("NSH1\ttitle\nV\tcolumn\nEND\n");
    reject("NSH1\ttitle\nS\tx\t0\nS\tx\t1\nV\tcolumn\nE\nEND\n");
    const char limit[] = "NSH1\ttitle\nS\tx\t2147483647\nV\tcolumn\nB\tAdd\tx\t1\nE\nEND\n";
    UiModel bounded;
    assert(bounded.parse(limit, sizeof(limit) - 1));
    assert(!bounded.press(1) && bounded.signals[0].value == 2147483647);
}
