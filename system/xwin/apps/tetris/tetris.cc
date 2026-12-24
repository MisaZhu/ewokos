/*
 * tetris - a complete Tetris game for the EwokOS X desktop.
 *
 * Board: 10 x 20, seven tetrominoes with the classic colors, 7-bag
 * randomizer, next queue (3), hold, ghost piece, wall kicks, lock delay,
 * soft/hard drop, line-clear scoring and level-based gravity.
 *
 * Controls:
 *   Left / Right  move
 *   Down          soft drop (+1 point per cell)
 *   Up / X        rotate clockwise
 *   Z             rotate counter-clockwise
 *   Space         hard drop (+2 points per cell)
 *   C             hold / swap
 *   P             pause / resume
 *   R             restart
 */

#include <Widget/Widget.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/RootWidget.h>
#include <x++/X.h>
#include <x++/XTheme.h>
#include <graph/graph.h>
#include <graph/graph_ex.h>
#include <font/font.h>
#include <ewoksys/keydef.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

using namespace Ewok;

namespace {

const int kCols = 10;
const int kRows = 20;
const int kTypes = 7;
const int kNext = 3;

const uint64_t kLockDelayMs = 500;
const int kMaxLockResets = 15;

/* ARGB colors: I, O, T, S, Z, J, L */
const uint32_t kColors[kTypes] = {
	0xff00e5ff, /* I cyan    */
	0xffffd400, /* O yellow  */
	0xffb14cff, /* T purple  */
	0xff3ddc5a, /* S green   */
	0xffff3b30, /* Z red     */
	0xff2f6bff, /* J blue    */
	0xffff9800  /* L orange  */
};

/* 4x4 spawn masks, bit (y*4+x) set means the cell is filled. */
const uint16_t kBaseMasks[kTypes] = {
	0x00f0, /* I */
	0x0066, /* O */
	0x0072, /* T */
	0x0036, /* S */
	0x0063, /* Z */
	0x0071, /* J */
	0x0074  /* L */
};

/* wall-kick candidates, tried in order */
const int kKicks[6][2] = {
	{0, 0}, {-1, 0}, {1, 0}, {-2, 0}, {2, 0}, {0, -1}
};

inline int imin(int a, int b) { return a < b ? a : b; }
inline int imax(int a, int b) { return a > b ? a : b; }
inline int iclamp(int v, int lo, int hi) {
	return v < lo ? lo : (v > hi ? hi : v);
}

uint16_t rotateMask(uint16_t m) {
	uint16_t r = 0;
	for(int y = 0; y < 4; y++) {
		for(int x = 0; x < 4; x++) {
			if(m & (1u << (y * 4 + x)))
				r |= (1u << (x * 4 + (3 - y)));
		}
	}
	return r;
}

/* mix percent% of a with the rest of b, keeping alpha = 0xff */
uint32_t mixColor(uint32_t a, uint32_t b, int percent) {
	int r = (color_r(a) * percent + color_r(b) * (100 - percent)) / 100;
	int g = (color_g(a) * percent + color_g(b) * (100 - percent)) / 100;
	int bl = (color_b(a) * percent + color_b(b) * (100 - percent)) / 100;
	return argb(0xff, r, g, bl);
}

void drawFrame(graph_t* g, int x, int y, int w, int h, uint32_t color, int t) {
	if(w <= 0 || h <= 0 || t <= 0)
		return;
	graph_fill_rect(g, x, y, w, t, color);
	graph_fill_rect(g, x, y + h - t, w, t, color);
	graph_fill_rect(g, x, y, t, h, color);
	graph_fill_rect(g, x + w - t, y, t, h, color);
}

void drawBlock(graph_t* g, int x, int y, int s, uint32_t color) {
	if(s < 4)
		return;
	uint32_t dark = graph_get_dark_color(color);
	uint32_t bright = graph_get_bright_color(color);
	int bevel = imax(2, s / 6);

	graph_fill_rect(g, x, y, s, s, dark);
	graph_fill_rect(g, x + 1, y + 1, s - 2, s - 2, color);
	graph_fill_rect(g, x + 1, y + 1, s - 2, bevel, bright);
	graph_fill_rect(g, x + 1, y + 1, bevel, s - 2, bright);
	graph_fill_rect(g, x + 1, y + s - 1 - bevel, s - 2, bevel, dark);
	graph_fill_rect(g, x + s - 1 - bevel, y + 1, bevel, s - 2, dark);
}

void drawGhostBlock(graph_t* g, int x, int y, int s, uint32_t color) {
	if(s < 4)
		return;
	uint32_t dim = mixColor(color, 0xff14141e, 30);
	graph_fill_rect(g, x + 2, y + 2, s - 4, s - 4, dim);
	drawFrame(g, x + 1, y + 1, s - 2, s - 2, mixColor(color, 0xff14141e, 55), 1);
}

} /* namespace */

class TetrisWidget: public Widget {
	uint8_t board_[kRows][kCols];
	uint16_t masks_[kTypes][4];

	int curType_;
	int curRot_;
	int px_;
	int py_;

	int nextQ_[kNext];
	int holdType_;
	bool holdUsed_;

	int score_;
	int lines_;
	int level_;

	bool paused_;
	bool gameOver_;
	bool grounded_;

	uint64_t lastGravity_;
	uint64_t lockStart_;
	int lockResets_;

	int bag_[kTypes];
	int bagIdx_;

	/* ---------------- randomizer ---------------- */

	void refillBag() {
		for(int i = 0; i < kTypes; i++)
			bag_[i] = i;
		for(int i = kTypes - 1; i > 0; i--) {
			int j = rand() % (i + 1);
			int t = bag_[i];
			bag_[i] = bag_[j];
			bag_[j] = t;
		}
		bagIdx_ = 0;
	}

	int bagNext() {
		if(bagIdx_ >= kTypes)
			refillBag();
		return bag_[bagIdx_++];
	}

	int takeNext() {
		int t = nextQ_[0];
		for(int i = 1; i < kNext; i++)
			nextQ_[i - 1] = nextQ_[i];
		nextQ_[kNext - 1] = bagNext();
		return t;
	}

	/* ---------------- board / piece ---------------- */

	bool collides(int type, int rot, int x, int y) const {
		uint16_t m = masks_[type][rot];
		for(int cy = 0; cy < 4; cy++) {
			for(int cx = 0; cx < 4; cx++) {
				if(!(m & (1u << (cy * 4 + cx))))
					continue;
				int bx = x + cx;
				int by = y + cy;
				if(bx < 0 || bx >= kCols || by >= kRows)
					return true;
				if(by >= 0 && board_[by][bx])
					return true;
			}
		}
		return false;
	}

	void refreshGround(bool moved) {
		bool onGround = collides(curType_, curRot_, px_, py_ + 1);
		if(!onGround) {
			grounded_ = false;
			return;
		}

		if(!grounded_) {
			grounded_ = true;
			lockStart_ = kernel_tic_ms(0);
			lockResets_ = 0;
		}
		else if(moved && lockResets_ < kMaxLockResets) {
			lockStart_ = kernel_tic_ms(0);
			lockResets_++;
		}
	}

	void spawn(int type) {
		curType_ = type;
		curRot_ = 0;
		px_ = 3;
		py_ = 0;
		grounded_ = false;
		lockResets_ = 0;
		lastGravity_ = kernel_tic_ms(0);

		if(collides(curType_, curRot_, px_, py_))
			gameOver_ = true;
	}

	bool tryMove(int dx, int dy, bool award /* soft-drop scores +1/cell */) {
		if(gameOver_ || paused_)
			return false;
		if(collides(curType_, curRot_, px_ + dx, py_ + dy))
			return false;

		px_ += dx;
		py_ += dy;
		if(award && dy > 0)
			score_++;

		refreshGround(true);
		update();
		return true;
	}

	bool tryRotate(int dir) {
		if(gameOver_ || paused_)
			return false;

		int nr = (curRot_ + dir + 4) % 4;
		for(int i = 0; i < 6; i++) {
			int nx = px_ + kKicks[i][0];
			int ny = py_ + kKicks[i][1];
			if(!collides(curType_, nr, nx, ny)) {
				curRot_ = nr;
				px_ = nx;
				py_ = ny;
				refreshGround(true);
				update();
				return true;
			}
		}
		return false;
	}

	int clearLines() {
		int cleared = 0;
		int y = kRows - 1;
		while(y >= 0) {
			bool full = true;
			for(int x = 0; x < kCols; x++) {
				if(board_[y][x] == 0) {
					full = false;
					break;
				}
			}

			if(!full) {
				y--;
				continue;
			}

			for(int yy = y; yy > 0; yy--)
				memcpy(board_[yy], board_[yy - 1], kCols);
			memset(board_[0], 0, kCols);
			cleared++;
		}
		return cleared;
	}

	void lockPiece() {
		uint16_t m = masks_[curType_][curRot_];
		bool topOut = false;

		for(int cy = 0; cy < 4; cy++) {
			for(int cx = 0; cx < 4; cx++) {
				if(!(m & (1u << (cy * 4 + cx))))
					continue;
				int bx = px_ + cx;
				int by = py_ + cy;
				if(by < 0) {
					topOut = true;
					continue;
				}
				if(bx >= 0 && bx < kCols && by < kRows)
					board_[by][bx] = (uint8_t)(curType_ + 1);
			}
		}

		int cleared = clearLines();
		if(cleared > 0) {
			static const int scoreTable[5] = {0, 100, 300, 500, 800};
			score_ += scoreTable[cleared] * level_;
			lines_ += cleared;
			level_ = lines_ / 10 + 1;
		}

		if(topOut) {
			gameOver_ = true;
			return;
		}

		holdUsed_ = false;
		spawn(takeNext());
		if(!gameOver_)
			refreshGround(false);
	}

	void softDrop() {
		if(tryMove(0, 1, true))
			return;
		refreshGround(false);
	}

	void hardDrop() {
		if(gameOver_ || paused_)
			return;

		int dropped = 0;
		while(!collides(curType_, curRot_, px_, py_ + 1)) {
			py_++;
			dropped++;
		}
		score_ += dropped * 2;
		lockPiece();
		update();
	}

	void doHold() {
		if(gameOver_ || paused_ || holdUsed_)
			return;

		int t = holdType_;
		holdType_ = curType_;
		holdUsed_ = true;

		if(t < 0)
			spawn(takeNext());
		else
			spawn(t);
		update();
	}

	void resetGame() {
		memset(board_, 0, sizeof(board_));
		score_ = 0;
		lines_ = 0;
		level_ = 1;
		holdType_ = -1;
		holdUsed_ = false;
		paused_ = false;
		gameOver_ = false;
		grounded_ = false;
		lockResets_ = 0;

		refillBag();
		for(int i = 0; i < kNext; i++)
			nextQ_[i] = bagNext();

		spawn(takeNext());
		refreshGround(false);
		lastGravity_ = kernel_tic_ms(0);
		update();
	}

	int gravityMs() const {
		static const int table[] = {
			800, 720, 630, 550, 470, 380, 300, 220,
			160, 120, 100, 85, 70, 60, 50
		};
		int n = (int)(sizeof(table) / sizeof(table[0]));
		int lv = level_ < 1 ? 1 : level_;
		return lv <= n ? table[lv - 1] : 50;
	}

	/* ---------------- drawing ---------------- */

	void drawMiniBox(graph_t* g, int x, int y, int w, int h, int s, int type) {
		graph_fill_rect(g, x, y, w, h, 0xff0a0a10);
		drawFrame(g, x, y, w, h, 0xff2a2a3c, 1);

		if(type < 0 || type >= kTypes)
			return;

		uint16_t m = masks_[type][0];
		int minx = 4, maxx = -1, miny = 4, maxy = -1;
		for(int cy = 0; cy < 4; cy++) {
			for(int cx = 0; cx < 4; cx++) {
				if(!(m & (1u << (cy * 4 + cx))))
					continue;
				if(cx < minx) minx = cx;
				if(cx > maxx) maxx = cx;
				if(cy < miny) miny = cy;
				if(cy > maxy) maxy = cy;
			}
		}
		if(maxx < minx || maxy < miny)
			return;

		int pw = (maxx - minx + 1) * s;
		int ph = (maxy - miny + 1) * s;
		int ox = x + (w - pw) / 2 - minx * s;
		int oy = y + (h - ph) / 2 - miny * s;

		for(int cy = 0; cy < 4; cy++) {
			for(int cx = 0; cx < 4; cx++) {
				if(m & (1u << (cy * 4 + cx)))
					drawBlock(g, ox + cx * s, oy + cy * s, s, kColors[type]);
			}
		}
	}

	void drawStat(graph_t* g, font_t* font, uint32_t fs,
			int x, int y, int w, const char* label,
			const char* value, uint32_t labelColor, uint32_t valueColor) {
		if(font == NULL)
			return;
		graph_draw_text_font(g, x, y, label, font, fs, labelColor);

		uint32_t tw = 0;
		font_text_size(value, font, fs, &tw, NULL);
		graph_draw_text_font(g, x + w - (int)tw, y, value, font, fs, valueColor);
	}

	void drawPanel(graph_t* g, XTheme* theme, int x, int y, int w, int h, int cell) {
		font_t* font = theme->getFont();
		uint32_t fs = theme->basic.fontSize > 0 ? theme->basic.fontSize : 12;
		uint32_t fgColor = 0xffe8e8f0;
		uint32_t dimColor = 0xff8a8aa0;
		uint32_t accent = 0xff00e5ff;
		int cy = y;

		if(font != NULL)
			graph_draw_text_font(g, x, cy, "TETRIS", font, fs + 6, accent);
		cy += (int)fs + 12;

		int miniS = imax(8, cell * 3 / 5);
		int boxW = miniS * 4;
		int boxH = miniS * 4;
		if(boxW > w)
			boxW = w;

		if(font != NULL && cy + (int)fs <= y + h)
			graph_draw_text_font(g, x, cy, "HOLD", font, fs, dimColor);
		cy += (int)fs + 4;
		if(cy + boxH <= y + h)
			drawMiniBox(g, x, cy, boxW, boxH, miniS, holdType_);
		cy += boxH + 10;

		if(font != NULL && cy + (int)fs <= y + h)
			graph_draw_text_font(g, x, cy, "NEXT", font, fs, dimColor);
		cy += (int)fs + 4;
		for(int i = 0; i < kNext && cy + boxH <= y + h; i++) {
			drawMiniBox(g, x, cy, boxW, boxH, miniS, nextQ_[i]);
			cy += boxH + 4;
		}
		cy += 8;

		char buf[32];
		if(cy + (int)fs <= y + h) {
			snprintf(buf, sizeof(buf), "%d", score_);
			drawStat(g, font, fs, x, cy, w, "SCORE", buf, dimColor, fgColor);
			cy += (int)fs + 6;
		}
		if(cy + (int)fs <= y + h) {
			snprintf(buf, sizeof(buf), "%d", lines_);
			drawStat(g, font, fs, x, cy, w, "LINES", buf, dimColor, fgColor);
			cy += (int)fs + 6;
		}
		if(cy + (int)fs <= y + h) {
			snprintf(buf, sizeof(buf), "%d", level_);
			drawStat(g, font, fs, x, cy, w, "LEVEL", buf, dimColor, accent);
			cy += (int)fs + 10;
		}

		static const char* help[] = {
			"LEFT/RIGHT move",
			"UP/X rotate",
			"Z rotate back",
			"DOWN soft drop",
			"SPACE hard drop",
			"C hold",
			"P pause",
			"R restart"
		};
		for(unsigned int i = 0; i < sizeof(help) / sizeof(help[0]); i++) {
			if(font == NULL || cy + (int)fs > y + h)
				break;
			graph_draw_text_font(g, x, cy, help[i], font, fs, dimColor);
			cy += (int)fs + 2;
		}
	}

	void drawOverlay(graph_t* g, XTheme* theme, int x, int y, int w, int h) {
		graph_fill_rect(g, x, y, w, h, 0xff08080e);

		font_t* font = theme->getFont();
		if(font == NULL)
			return;

		uint32_t fs = theme->basic.fontSize > 0 ? theme->basic.fontSize : 12;
		int lineH = (int)fs + 8;
		int cy = y + h / 2 - lineH;

		if(gameOver_) {
			graph_draw_text_font_align(g, x, cy, w, lineH * 2,
					"GAME OVER", font, fs + 8, 0xffff5a5a, FONT_ALIGN_CENTER);
			cy += lineH * 2 + 6;

			char buf[48];
			snprintf(buf, sizeof(buf), "SCORE %d", score_);
			graph_draw_text_font_align(g, x, cy, w, lineH,
					buf, font, fs + 2, 0xffe8e8f0, FONT_ALIGN_CENTER);
			cy += lineH + 4;
			graph_draw_text_font_align(g, x, cy, w, lineH,
					"PRESS R TO RESTART", font, fs, 0xff8a8aa0, FONT_ALIGN_CENTER);
		}
		else if(paused_) {
			graph_draw_text_font_align(g, x, cy, w, lineH * 2,
					"PAUSED", font, fs + 8, 0xff00e5ff, FONT_ALIGN_CENTER);
			cy += lineH * 2 + 6;
			graph_draw_text_font_align(g, x, cy, w, lineH,
					"PRESS P TO RESUME", font, fs, 0xff8a8aa0, FONT_ALIGN_CENTER);
		}
	}

	void drawBoard(graph_t* g, int x, int y, int cell) {
		int bw = cell * kCols;
		int bh = cell * kRows;

		graph_fill_rect(g, x, y, bw, bh, 0xff0b0b12);

		for(int i = 1; i < kCols; i++)
			graph_line(g, x + i * cell, y, x + i * cell, y + bh, 0xff1b1b28);
		for(int i = 1; i < kRows; i++)
			graph_line(g, x, y + i * cell, x + bw, y + i * cell, 0xff1b1b28);

		for(int cy = 0; cy < kRows; cy++) {
			for(int cx = 0; cx < kCols; cx++) {
				if(board_[cy][cx])
					drawBlock(g, x + cx * cell, y + cy * cell, cell,
							kColors[board_[cy][cx] - 1]);
			}
		}

		/* ghost piece */
		if(!gameOver_) {
			int gy = py_;
			while(!collides(curType_, curRot_, px_, gy + 1))
				gy++;
			if(gy != py_) {
				uint16_t m = masks_[curType_][curRot_];
				for(int cy = 0; cy < 4; cy++) {
					for(int cx = 0; cx < 4; cx++) {
						if(!(m & (1u << (cy * 4 + cx))))
							continue;
						int bx = px_ + cx;
						int by = gy + cy;
						if(by >= 0 && by < kRows)
							drawGhostBlock(g, x + bx * cell, y + by * cell,
									cell, kColors[curType_]);
					}
				}
			}
		}

		/* active piece */
		if(!gameOver_) {
			uint16_t m = masks_[curType_][curRot_];
			for(int cy = 0; cy < 4; cy++) {
				for(int cx = 0; cx < 4; cx++) {
					if(!(m & (1u << (cy * 4 + cx))))
						continue;
					int bx = px_ + cx;
					int by = py_ + cy;
					if(by >= 0 && by < kRows)
						drawBlock(g, x + bx * cell, y + by * cell, cell,
								kColors[curType_]);
				}
			}
		}

		drawFrame(g, x - 1, y - 1, bw + 2, bh + 2, 0xff3a3a50, 1);
	}

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, 0xff12121a);

		int pad = 12;
		int panelW = iclamp(r.w / 3, 110, 180);
		int availW = r.w - panelW - pad * 3;
		int availH = r.h - pad * 2;
		if(availW < kCols * 6)
			availW = kCols * 6;
		if(availH < kRows * 6)
			availH = kRows * 6;

		int cell = imin(availW / kCols, availH / kRows);
		if(cell < 6)
			cell = 6;

		int bw = cell * kCols;
		int bh = cell * kRows;
		int totalW = bw + pad + panelW;
		int bx = r.x + (r.w - totalW) / 2;
		int by = r.y + imax(pad, (r.h - bh) / 2);
		if(bx < r.x + pad)
			bx = r.x + pad;

		int panelX = bx + bw + pad;
		int panelH = imin(bh, r.h - (by - r.y) - pad);

		drawBoard(g, bx, by, cell);
		drawPanel(g, theme, panelX, by, panelW, panelH, cell);

		if(paused_ || gameOver_)
			drawOverlay(g, theme, bx, by, bw, bh);
	}

	bool onMouse(xevent_t* ev) {
		if(ev->state == MOUSE_STATE_DOWN) {
			RootWidget* root = getRoot();
			if(root != NULL)
				root->focus(this);
			if(getWin() != NULL)
				getWin()->callXIM(true);
			return true;
		}
		return false;
	}

	bool onIM(xevent_t* ev) {
		if(ev->state != XIM_STATE_PRESS)
			return true;

		int k = ev->value.im.value;
		if(k == KEY_LSHIFT || k == KEY_RSHIFT || k == KEY_CTRL)
			return true;

		if(gameOver_) {
			if(k == 'r' || k == 'R' || k == KEY_ENTER || k == KEY_SPACE)
				resetGame();
			return true;
		}

		if(k == 'r' || k == 'R') {
			resetGame();
			return true;
		}

		if(k == 'p' || k == 'P') {
			paused_ = !paused_;
			lastGravity_ = kernel_tic_ms(0);
			lockStart_ = lastGravity_;
			update();
			return true;
		}

		if(paused_)
			return true;

		switch(k) {
		case KEY_LEFT:
			tryMove(-1, 0, false);
			break;
		case KEY_RIGHT:
			tryMove(1, 0, false);
			break;
		case KEY_DOWN:
			softDrop();
			break;
		case KEY_UP:
		case 'x':
		case 'X':
			tryRotate(1);
			break;
		case 'z':
		case 'Z':
			tryRotate(-1);
			break;
		case KEY_SPACE:
			hardDrop();
			break;
		case 'c':
		case 'C':
			doHold();
			break;
		default:
			break;
		}
		return true;
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		(void)timerFPS;
		(void)timerSteps;

		if(gameOver_ || paused_)
			return;

		uint64_t now = kernel_tic_ms(0);

		if(grounded_) {
			if(now - lockStart_ >= kLockDelayMs) {
				lockPiece();
				update();
			}
			return;
		}

		if(now - lastGravity_ >= (uint64_t)gravityMs()) {
			lastGravity_ = now;
			if(!collides(curType_, curRot_, px_, py_ + 1))
				py_++;
			refreshGround(false);
			update();
		}
	}

public:
	TetrisWidget() {
		for(int t = 0; t < kTypes; t++) {
			masks_[t][0] = kBaseMasks[t];
			for(int r = 1; r < 4; r++)
				masks_[t][r] = rotateMask(masks_[t][r - 1]);
		}
		/* the O piece does not move when rotated */
		for(int r = 1; r < 4; r++)
			masks_[1][r] = masks_[1][0];

		srand((unsigned)(kernel_tic_ms(0) ^ ((uint64_t)getpid() << 16)));
		resetGame();
	}
};

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;

	X x;
	WidgetWin win;

	RootWidget* root = new RootWidget();
	win.setRoot(root);
	root->setType(Container::VERTICAL);
	root->setAlpha(false);

	TetrisWidget* game = new TetrisWidget();
	root->add(game);
	root->focus(game);

	if(!win.open(&x, -1, -1, -1, 420, 640, "Tetris",
				XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT)) {
		slog("tetris: open window failed\n");
		return -1;
	}

	win.callXIM(true);
	win.setTimer(30);
	widgetXRun(&x, &win);
	return 0;
}
