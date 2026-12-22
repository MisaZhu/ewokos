#include "../Game.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static void checkLines() {
    const int steps[] = {1,15,16,14};
    for (int step : steps) {
        Game g;
        int start = step == 14 ? 14 : 0;
        for (int k = 0; k < 6; ++k)
            if (k != 2) g.board[start + k*step] = 1;
        g.play(start + 2*step);
        assert(g.over() && g.winner == 1 && !g.thinking());
        for (int k = 0; k < 6; ++k) assert(g.winning[start + k*step]);
        g.reply();
        g.play(110);
        assert(g.count == 1);
        g.undo();
        assert(!g.over() && g.last == -1);
        for (bool marked : g.winning) assert(!marked);
    }
    Game edge;
    for (int p = 12; p < 16; ++p) edge.board[p] = 1;
    edge.play(16);
    assert(!edge.over());

    Game draw;
    for (int p = 0; p < 224; ++p)
        draw.board[p] = 1 + ((p%15 + 2*(p/15))%4)/2;
    draw.count = 224;
    draw.play(224);
    assert(draw.over() && !draw.winner && !draw.thinking());
}

static void checkAI() {
    for (int level = 0; level < 3; ++level) {
        Game g;
        g.setLevel(level);
        g.request(2);
        g.reply();
        assert(g.last == 112 && g.board[112] == 1 && !g.canUndo());
        g.play(113);
        g.reply();
        assert(g.count == 3 && g.board[g.last] == 1);
        g.undo();
        assert(g.last == 112 && g.count == 1 && !g.thinking());

        Game tactics;
        tactics.setLevel(level);
        tactics.request(2);
        tactics.board[14] = tactics.board[28] = tactics.board[42] = tactics.board[56] = 2;
        Game race = tactics;
        tactics.reply();
        assert(tactics.last == 70);
        race.board[220] = race.board[221] = race.board[223] = race.board[224] = 1;
        race.reply();
        assert(race.last == 222 && race.winner == 1);
    }
    Game fork;
    fork.board[0] = fork.board[1] = fork.board[2] = 1;
    fork.board[110] = fork.board[111] = fork.board[113] = 1;
    fork.toggleHint();
    assert(fork.hint == 112);
    Game defend;
    defend.board[0] = defend.board[1] = defend.board[2] = 1;
    defend.board[110] = defend.board[111] = defend.board[113] = 2;
    defend.toggleHint();
    assert(defend.hint == 112);

    Game mid;
    mid.board[99] = mid.board[110] = mid.board[114] = 2;
    mid.board[94] = mid.board[96] = mid.board[128] = 1;
    Game medium = mid;
    mid.toggleHint();
    assert(!memcmp(mid.board, medium.board, sizeof mid.board));
    medium.human = 2;
    medium.reply();
    assert(mid.hint != medium.last);
}

static void checkActions() {
    Game g;
    assert(g.level == 1 && g.human == 1 && !g.canUndo());
    g.toggleHint();
    assert(g.hint == 112);
    g.play(-1);
    g.play(225);
    assert(!g.count && g.hint == 112);
    g.play(112);
    g.play(113);
    assert(g.count == 1 && g.thinking() && g.hint == -1);
    g.undo();
    g.reply();
    assert(!g.count);
    g.play(112);
    g.reply();
    g.play(112);
    assert(g.count == 2);
    g.request(2);
    g.play(0);
    assert(g.pending == 2 && g.count == 2);
    g.cancel();
    g.toggleHint();
    assert(!g.pending && g.hint >= 0);
    g.setLevel(2);
    assert(g.hint == -1);
    g.request(2);
    g.confirm();
    assert(!g.count && g.thinking() && g.human == 2 && g.level == 2);
    g.request(1);
    g.reply();
    assert(g.count == 0 && !g.thinking());
}

int main() {
    checkLines();
    checkAI();
    checkActions();
    puts("Native Gomoku tests passed");
}
