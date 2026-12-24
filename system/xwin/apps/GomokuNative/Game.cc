#include "Game.h"
#include <stdlib.h>
#include <string.h>

namespace {
struct Direction { int x, y; };
constexpr Direction directions[] = {{1,0}, {0,1}, {1,1}, {-1,1}};

bool inside(int x, int y) {
    return x >= 0 && x < 15 && y >= 0 && y < 15;
}

bool markLine(const int* board, int point, bool* winning) {
    for (Direction d : directions) {
        const int step = 15 * d.y + d.x;
        int x = point % 15, y = point / 15;
        while (inside(x-d.x, y-d.y) && board[15*y+x-step] == board[point]) {
            x -= d.x;
            y -= d.y;
        }
        const int start = 15*y+x;
        int length = 0;
        while (inside(x,y) && board[15*y+x] == board[point]) {
            ++length;
            x += d.x;
            y += d.y;
        }
        if (length >= 5) {
            for (int k = 0; k < length; ++k)
                winning[start + k*step] = true;
            return true;
        }
    }
    return false;
}

constexpr int win = 1000000;
constexpr int weights[] = {0, 2, 40, 1200, win};
constexpr int forkThreat = -2;

struct Move {
    int point, attack, defense, forced;
    // Fixed point equivalent of the original attack + 0.9 * defense.
    int score() const { return 10 * attack + 9 * defense; }
};

Move evaluate(const int* board, int point, int side) {
    Move m = {point, 0, 0, -1};
    // Count each five-cell window through this empty intersection.
    for (Direction d : directions) {
        const int step = 15*d.y + d.x;
        for (int offset = 0; offset < 5; ++offset) {
            const int x = point%15 - offset*d.x, y = point/15 - offset*d.y;
            if (!inside(x,y) || !inside(x+4*d.x, y+4*d.y)) continue;
            int own = 0, other = 0, gap = -1;
            for (int k = 0; k < 5; ++k) {
                const int p = 15*y+x + k*step;
                if (board[p] == side) ++own;
                else if (board[p]) ++other;
                else if (p != point) gap = p;
            }
            if (!other) {
                m.attack += weights[own];
                // Two distinct completion points cannot both be blocked.
                if (own == 3 && m.forced != gap)
                    m.forced = m.forced == -1 ? gap : forkThreat;
            }
            if (!own) m.defense += weights[other];
        }
    }
    return m;
}

int choose(int* board, int side, int level) {
    Move candidates[225];
    int n = 0, block = -1, first = -1;
    for (int p = 0; p < 225; ++p) {
        if (board[p]) continue;
        if (first < 0) first = p;
        const Move m = evaluate(board, p, side);
        if (m.attack >= win) return p;
        if (m.defense >= win) block = p;
        if (!m.score()) continue;
        // Preserve row-major tie order across all three levels.
        int i = n++;
        while (i > 0 && candidates[i-1].score() < m.score()) {
            candidates[i] = candidates[i-1];
            --i;
        }
        candidates[i] = m;
    }
    if (block >= 0) return block;
    if (!n) return board[112] ? first : 112;
    if (level == 0) return candidates[rand() % (n < 8 ? n : 8)].point;
    if (level == 1) return candidates[0].point;

    for (int i = 0; i < n; ++i)
        if (candidates[i].forced == forkThreat) return candidates[i].point;

    // Penalize each of the ten strongest moves by the best opposing reply.
    int best = 0, choice = -1;
    for (int i = 0; i < n && i < 10; ++i) {
        const Move& m = candidates[i];
        board[m.point] = side;
        int counter = 0;
        for (int j = 0; j < n; ++j) {
            const int p = candidates[j].point;
            if (i == j || (m.forced >= 0 && p != m.forced)) continue;
            const Move reply = evaluate(board, p, 3-side);
            const int threat = reply.forced == forkThreat ? 50000 : reply.attack;
            if (threat > counter) counter = threat;
        }
        board[m.point] = 0;
        const int score = m.score() - 10*counter;
        if (choice < 0 || score > best) {
            best = score;
            choice = m.point;
        }
    }
    return choice;
}
}

void Game::place(int index) {
    if (index < 0 || index >= 225 || board[index]) return;
    hint = -1;
    last = index;
    board[index] = count % 2 + 1;
    history[count++] = index;
    if (markLine(board, index, winning)) winner = board[index];
}

void Game::play(int index) {
    if (!over() && !thinking() && !pending) place(index);
}

void Game::reply() {
    if (thinking()) place(choose(board, 3-human, level));
}

void Game::undo() {
    if (!canUndo()) return;
    do {
        board[history[--count]] = 0;
    } while (count % 2 + 1 != human);
    last = count ? history[count-1] : -1;
    hint = -1;
    pending = winner = 0;
    memset(winning, 0, sizeof winning);
}

void Game::toggleHint() {
    if (!over() && !thinking() && !pending)
        hint = hint < 0 ? choose(board, human, 2) : -1;
}

void Game::setLevel(int difficulty) {
    if (difficulty < 0 || difficulty > 2) return;
    level = difficulty;
    hint = -1;
}

void Game::restart(int side) {
    human = side;
    pending = winner = count = 0;
    last = hint = -1;
    memset(board, 0, sizeof board);
    memset(winning, 0, sizeof winning);
}

void Game::request(int side) {
    if (side != 1 && side != 2) return;
    if (canUndo() && !over()) pending = side;
    else restart(side);
}

void Game::confirm() {
    if (pending) restart(pending);
}
