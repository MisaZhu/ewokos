#pragma once

// Cells use row * 15 + column. Black (1) always moves before white (2).
class Game {
public:
    int board[225] = {};
    bool winning[225] = {};
    int count = 0, last = -1, hint = -1, level = 1;
    int human = 1, pending = 0, winner = 0;

    bool over() const { return winner != 0 || count == 225; }
    bool thinking() const { return !over() && count % 2 + 1 != human; }
    bool canUndo() const { return count >= human; }

    void play(int index);
    void reply();
    void undo();
    void toggleHint();
    void setLevel(int difficulty);
    void request(int side);
    void confirm();
    void cancel() { pending = 0; }

private:
    int history[225] = {};
    void place(int index);
    void restart(int side);
};
