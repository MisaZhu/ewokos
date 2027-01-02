#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>
#include <stdint.h>
#include <gterminal/gterminal.h>
#include <ewoksys/keydef.h>
#include <font/font.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TERM_STATE_UNDERLINE  0x01
#define TERM_STATE_REVERSE    0x02
#define TERM_STATE_FLASH      0x04
#define TERM_STATE_HIDE       0x08
#define TERM_STATE_HIGH_LIGHT 0x10

#define  ESC_CMD 033

/* ---------- text selection ---------- */

/* Map a paint-relative pixel onto an absolute textgrid cell, clamped to the
 * visible window: dragging beyond an edge selects the edge row, the caller
 * scrolls, and the next event re-clamps one row further. */
static void px_to_cell(gterminal_t* terminal, int32_t px, int32_t py,
        int32_t* col, int32_t* row) {
    *col = -1;
    *row = -1;
    if(terminal == NULL || terminal->textgrid == NULL)
        return;
    textgrid_t* tg = terminal->textgrid;
    if(tg->grid == NULL || tg->cols == 0 || tg->rows == 0 ||
            terminal->char_w == 0 || terminal->char_h == 0)
        return;

    int32_t c = px / (int32_t)terminal->char_w;
    if(c < 0)
        c = 0;
    else if(c >= (int32_t)tg->cols)
        c = (int32_t)tg->cols - 1;

    int32_t first = (int32_t)terminal->textgrid_start_row + terminal->scroll_offset;
    int32_t r = first + py / (int32_t)terminal->char_h;
    if(r < first)
        r = first;
    if(r > first + (int32_t)terminal->rows - 1)
        r = first + (int32_t)terminal->rows - 1;
    if(r < 0)
        r = 0;
    if(r >= (int32_t)tg->rows)
        r = (int32_t)tg->rows - 1;

    *col = c;
    *row = r;
}

static bool cell_in_selection(gterminal_t* terminal, int32_t row, int32_t col) {
    if(terminal == NULL || !terminal->selection.visible)
        return false;
    int32_t r1 = terminal->selection.anchor_row;
    int32_t c1 = terminal->selection.anchor_col;
    int32_t r2 = terminal->selection.cur_row;
    int32_t c2 = terminal->selection.cur_col;
    if(r1 > r2 || (r1 == r2 && c1 > c2)) {
        int32_t t = r1; r1 = r2; r2 = t;
        t = c1; c1 = c2; c2 = t;
    }
    if(row < r1 || row > r2)
        return false;
    if((row == r1 && col < c1) || (row == r2 && col > c2))
        return false;
    return true;
}

void gterminal_select_begin_at(gterminal_t* terminal, int32_t px, int32_t py) {
    if(terminal == NULL)
        return;
    int32_t col, row;
    px_to_cell(terminal, px, py, &col, &row);
    if(row < 0)
        return;
    terminal->selection.anchor_row = row;
    terminal->selection.anchor_col = col;
    terminal->selection.cur_row = row;
    terminal->selection.cur_col = col;
    terminal->selection.visible = true;
    terminal->selection.dragging = true;
}

void gterminal_select_extend_at(gterminal_t* terminal, int32_t px, int32_t py) {
    if(terminal == NULL || !terminal->selection.visible)
        return;
    int32_t col, row;
    px_to_cell(terminal, px, py, &col, &row);
    if(row < 0)
        return;
    terminal->selection.cur_row = row;
    terminal->selection.cur_col = col;
}

void gterminal_select_end(gterminal_t* terminal) {
    if(terminal == NULL)
        return;
    terminal->selection.dragging = false;
}

void gterminal_select_clear(gterminal_t* terminal) {
    if(terminal == NULL)
        return;
    terminal->selection.visible = false;
    terminal->selection.dragging = false;
}

bool gterminal_cell_selected_at(gterminal_t* terminal, int32_t px, int32_t py) {
    int32_t col, row;
    px_to_cell(terminal, px, py, &col, &row);
    if(row < 0)
        return false;
    return cell_in_selection(terminal, row, col);
}

char* gterminal_select_copy(gterminal_t* terminal) {
    if(terminal == NULL || terminal->textgrid == NULL ||
            !terminal->selection.visible)
        return NULL;
    textgrid_t* tg = terminal->textgrid;
    if(tg->grid == NULL || tg->cols == 0 || tg->rows == 0)
        return NULL;

    int32_t r1 = terminal->selection.anchor_row;
    int32_t c1 = terminal->selection.anchor_col;
    int32_t r2 = terminal->selection.cur_row;
    int32_t c2 = terminal->selection.cur_col;
    if(r1 > r2 || (r1 == r2 && c1 > c2)) {
        int32_t t = r1; r1 = r2; r2 = t;
        t = c1; c1 = c2; c2 = t;
    }
    if(r2 >= (int32_t)tg->rows)
        r2 = (int32_t)tg->rows - 1;
    if(r1 > r2 || r1 < 0)
        return NULL;

    /* pass 1: exact UTF-8 byte count, trailing blanks trimmed */
    uint32_t total = 0;
    for(int32_t row = r1; row <= r2; row++) {
        /* per-row range: only the first row is clipped on the left (c1) and
         * only the last row on the right (c2); middle rows copy whole lines,
         * matching the full-row highlight */
        int32_t start = (row == r1) ? c1 : 0;
        int32_t end = (row == r2) ? c2 : (int32_t)tg->cols - 1;
        while(end >= start) {
            UNICODE16 ch = tg->grid[row * tg->cols + end].c;
            if(ch != 0 && ch != ' ')
                break;
            end--;
        }
        for(int32_t col = start; col <= end; col++) {
            UNICODE16 ch = tg->grid[row * tg->cols + col].c;
            if(ch == 0)
                ch = ' ';
            total += (ch < 0x80) ? 1 : ((ch < 0x800) ? 2 : 3);
        }
        total++; /* line separator */
    }

    char* out = (char*)malloc(total);
    if(out == NULL)
        return NULL;

    uint32_t oi = 0;
    for(int32_t row = r1; row <= r2; row++) {
        int32_t start = (row == r1) ? c1 : 0;
        int32_t end = (row == r2) ? c2 : (int32_t)tg->cols - 1;
        while(end >= start) {
            UNICODE16 ch = tg->grid[row * tg->cols + end].c;
            if(ch != 0 && ch != ' ')
                break;
            end--;
        }
        for(int32_t col = start; col <= end; col++) {
            UNICODE16 ch = tg->grid[row * tg->cols + col].c;
            if(ch == 0)
                ch = ' ';
            if(ch < 0x80) {
                out[oi++] = (char)ch;
            }
            else if(ch < 0x800) {
                out[oi++] = (char)(0xC0 | (ch >> 6));
                out[oi++] = (char)(0x80 | (ch & 0x3F));
            }
            else {
                out[oi++] = (char)(0xE0 | (ch >> 12));
                out[oi++] = (char)(0x80 | ((ch >> 6) & 0x3F));
                out[oi++] = (char)(0x80 | (ch & 0x3F));
            }
        }
        if(row < r2)
            out[oi++] = '\n';
    }
    out[oi] = '\0';
    return out;
}

static gpos_t get_pos(gterminal_t* terminal, int x, int y, int w, int h) {
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    if(terminal == NULL || terminal->textgrid == NULL ||
            terminal->textgrid->grid == NULL ||
            terminal->textgrid->cols == 0 || terminal->textgrid->rows == 0) {
        gpos_t empty = {0, 0};
        return empty;
    }
    int row = terminal->textgrid->curs_y - terminal->textgrid_start_row;
    if(row < 0)
        row = 0;

    uint32_t at = terminal->textgrid->curs_x + (terminal->textgrid->curs_y*terminal->textgrid->cols);
    uint32_t total = terminal->textgrid->total_rows * terminal->textgrid->cols;
    if(total == 0 || at >= total) {
        gpos_t empty = {0, 0};
        return empty;
    }
    //int col = terminal->textgrid->curs_x + 1;
    int col = terminal->textgrid->curs_x;
    if(terminal->textgrid->grid[at].c == '\n') {
        col = 0;
        row++;
    }

    gpos_t ret = { col*terminal->char_w, row*terminal->char_h};
    return ret;
}


static void draw_curs(gterminal_t* terminal, graph_t* g, int x, int y, int w, int h) {
    if(terminal == NULL || terminal->textgrid == NULL ||
            terminal->textgrid->grid == NULL ||
            terminal->char_h <= 4 ||
            !terminal->flash_show || !terminal->show_curs || terminal->scroll_offset != 0)
        return;
    gpos_t pos = get_pos(terminal, x, y, w, h);
    graph_fill_rect(g, x+ pos.x, y + pos.y+4, 4, terminal->char_h-4, terminal->fg_color);
}

static uint32_t g_color(gterminal_t* terminal, uint32_t esc_color, uint8_t fg) {
    if(fg != 0)
        esc_color += 10;
    if(esc_color < 40 || esc_color > 47)
        return 0;

    uint32_t colors[8] = {
            0xff000000, //BLACK
            0xffbb0000, //RED
            0xff00bb00, //GREEN
            0xffbbbb00, //YELLOW
            0xff0000bb, //BLUE
            0xffbb0066, //PURPLE
            0xff00bbbb, //CYAN
            0xffbbbbbb  //WHITE
        };

    uint32_t colorsHi[8] = {
            0xff666666, //BLACK
            0xffff0000, //RED
            0xff00ff00, //GREEN
            0xffffff00, //YELLOW
            0xff0000ff, //BLUE
            0xffff0088, //PURPLE
            0xff00ffff, //CYAN
            0xffffffff  //WHITE
        };

    if((terminal->term_conf.state & TERM_STATE_HIGH_LIGHT) != 0)
        return colorsHi[esc_color-40];
    return colors[esc_color-40];
}

static uint32_t color256(uint8_t idx) {
    if(idx < 8) {
        uint32_t colors[8] = {
            0xff000000, 0xffbb0000, 0xff00bb00, 0xffbbbb00,
            0xff0000bb, 0xffbb0066, 0xff00bbbb, 0xffbbbbbb
        };
        return colors[idx];
    }
    else if(idx < 16) {
        uint32_t colors[8] = {
            0xff666666, 0xffff0000, 0xff00ff00, 0xffffff00,
            0xff0000ff, 0xffff0088, 0xff00ffff, 0xffffffff
        };
        return colors[idx - 8];
    }
    else if(idx < 232) {
        idx -= 16;
        uint8_t r = (idx / 36) * 51;
        uint8_t g = ((idx % 36) / 6) * 51;
        uint8_t b = (idx % 6) * 51;
        return 0xff000000 | (r << 16) | (g << 8) | b;
    }
    else {
        uint8_t gray = (idx - 232) * 10 + 8;
        return 0xff000000 | (gray << 16) | (gray << 8) | gray;
    }
}

static void sgr_reset(gterminal_t* terminal) {
    terminal->term_conf.state = 0;
    terminal->term_conf.bg_color = 0;
    terminal->term_conf.fg_color = 0;
    terminal->term_conf.set = 0;
}

static void do_esc_color(gterminal_t* terminal, uint16_t* values, uint8_t vnum) {
    /* ECMA-48: "CSI m" with no parameters means SGR 0. xterm's sgr0 is exactly
     * "\E[m", so ignoring the empty form would latch the previous attributes
     * (e.g. reverse video from a title line) onto every following cell. */
    if(vnum == 0) {
        sgr_reset(terminal);
        return;
    }
    for(uint8_t i=0; i<vnum; i++) {
        uint16_t v = values[i];
        if(v == 0) {
            sgr_reset(terminal);
        }
        else if(v == 1) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state |= TERM_STATE_HIGH_LIGHT;
        }
        else if(v == 4) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state |= TERM_STATE_UNDERLINE;
        }
        else if(v == 5) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state |= TERM_STATE_FLASH;
        }
        else if(v == 7) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state |= TERM_STATE_REVERSE;
        }
        else if(v == 22 || v == 21) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state &= ~TERM_STATE_HIGH_LIGHT;
        }
        else if(v == 24) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state &= ~TERM_STATE_UNDERLINE;
        }
        else if(v == 25) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state &= ~TERM_STATE_FLASH;
        }
        else if(v == 28) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state &= ~TERM_STATE_HIDE;
        }
        else if(v == 27) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state &= ~TERM_STATE_REVERSE;
        }
        else if(v == 8) {
            terminal->term_conf.set = 1;
            terminal->term_conf.state |= TERM_STATE_HIDE;
        }
        else if(v == 38) {
            terminal->term_conf.set = 1;
            if(i + 2 < vnum && values[i+1] == 5) {
                terminal->term_conf.fg_color = color256(values[i+2]);
                i += 2;
            }
            else if(i + 4 < vnum && values[i+1] == 2) {
                terminal->term_conf.fg_color = 0xff000000 |
                    ((values[i+2] & 0xff) << 16) |
                    ((values[i+3] & 0xff) << 8) |
                    (values[i+4] & 0xff);
                i += 4;
            }
            else {
                terminal->term_conf.fg_color = 0;
            }
        }
        else if(v == 39) {
            terminal->term_conf.set = 1;
            terminal->term_conf.fg_color = 0;
        }
        else if(v >= 30 && v <= 37) {
            terminal->term_conf.set = 1;
            terminal->term_conf.fg_color = g_color(terminal, v + 10, 0);
        }
        else if(v == 48) {
            terminal->term_conf.set = 1;
            if(i + 2 < vnum && values[i+1] == 5) {
                terminal->term_conf.bg_color = color256(values[i+2]);
                i += 2;
            }
            else if(i + 4 < vnum && values[i+1] == 2) {
                terminal->term_conf.bg_color = 0xff000000 |
                    ((values[i+2] & 0xff) << 16) |
                    ((values[i+3] & 0xff) << 8) |
                    (values[i+4] & 0xff);
                i += 4;
            }
            else {
                terminal->term_conf.bg_color = 0;
            }
        }
        else if(v == 49) {
            terminal->term_conf.set = 1;
            terminal->term_conf.bg_color = 0;
        }
        else if(v >= 40 && v <= 47) {
            terminal->term_conf.set = 1;
            terminal->term_conf.bg_color = g_color(terminal, v, 0);
        }
    }
}

static void run_esc_cmd(gterminal_t* terminal, UNICODE16 cmd, uint16_t* values, uint8_t vnum, bool private_mode) {
    if(terminal == NULL)
        return;

    if(cmd == 'm') {
        do_esc_color(terminal, values, vnum);
        return;
    }
    else if(cmd == 'l') {
        if(private_mode) {
            if(vnum > 0 && values[0] == 25)
                terminal->show_curs = false;
        }
        return;
    }
    else if(cmd == 'h') {
        if(private_mode) {
            if(vnum > 0 && values[0] == 25)
                terminal->show_curs = true;
        }
        return;
    }

    textgrid_t* tg = terminal->textgrid;
    if(tg == NULL || tg->grid == NULL || tg->cols == 0 || terminal->rows == 0)
        return;

    int32_t top_row = terminal->textgrid_start_row;
    int32_t bottom_row = top_row + (int32_t)terminal->rows - 1;
    uint32_t eff_scroll_top = terminal->scroll_top;
    uint32_t eff_scroll_bottom = (terminal->scroll_bottom < terminal->rows) ?
        terminal->scroll_bottom : (terminal->rows - 1);

    if(cmd == 'J') {
        /* Erased cells take the current attributes, like on a real terminal,
         * so cleared areas stay consistent with subsequently written text. */
        textchar_t tch = {0};
        if(terminal->term_conf.set) {
            tch.bg_color = terminal->term_conf.bg_color;
            tch.color = terminal->term_conf.fg_color;
            tch.state = terminal->term_conf.state;
        }
        
        if(vnum == 0 || values[0] == 0) {
            for(uint16_t x = tg->curs_x; x < tg->cols; x++)
                textgrid_put(tg, x, tg->curs_y, &tch);
            /* Clear (and thereby back) all the way to the bottom of the visible
             * window, not just to the last produced row. textgrid_put grows the
             * grid on demand, so capping at tg->rows would leave the lower part
             * of a full-screen app's window (e.g. vi) unbacked and unpainted. */
            for(int32_t y = tg->curs_y + 1; y <= bottom_row; y++)
                for(uint16_t x = 0; x < tg->cols; x++)
                    textgrid_put(tg, x, y, &tch);
        }
        else if(values[0] == 1) {
            for(int32_t y = top_row; y < tg->curs_y && y < (int32_t)tg->rows; y++)
                for(uint16_t x = 0; x < tg->cols; x++)
                    textgrid_put(tg, x, y, &tch);
            for(uint16_t x = 0; x <= tg->curs_x; x++)
                textgrid_put(tg, x, tg->curs_y, &tch);
        }
        else if(values[0] == 2) {
            /* Erase the entire visible window: back every row up to bottom_row
             * so the whole screen is cleared even before any content exists. */
            for(int32_t y = top_row; y <= bottom_row; y++)
                for(uint16_t x = 0; x < tg->cols; x++)
                    textgrid_put(tg, x, y, &tch);
            textgrid_move_to(tg, 0, top_row);
        }
        else if(values[0] == 3) {
            textgrid_clear(tg);
            textgrid_move_to(tg, 0, top_row);
        }
    }
    else if(cmd == 'K') {
        textchar_t tch = {0};
        if(terminal->term_conf.set) {
            tch.bg_color = terminal->term_conf.bg_color;
            tch.color = terminal->term_conf.fg_color;
            tch.state = terminal->term_conf.state;
        }
        if(vnum == 0 || values[0] == 0) {
            for(uint16_t x = tg->curs_x; x < tg->cols; x++)
                textgrid_put(tg, x, tg->curs_y, &tch);
        }
        else if(values[0] == 1) {
            for(uint16_t x = 0; x <= tg->curs_x; x++)
                textgrid_put(tg, x, tg->curs_y, &tch);
        }
        else if(values[0] == 2) {
            for(uint16_t x = 0; x < tg->cols; x++)
                textgrid_put(tg, x, tg->curs_y, &tch);
        }
    }
    else if(cmd == 'H' || cmd == 'f') {
        uint16_t row = (vnum >= 1 && values[0] > 0) ? values[0] - 1 : 0;
        uint16_t col = (vnum >= 2 && values[1] > 0) ? values[1] - 1 : 0;
        if(row >= terminal->rows) row = terminal->rows - 1;
        if(col >= tg->cols) col = tg->cols - 1;
        textgrid_move_to(tg, col, row + top_row);
    }
    else if(cmd == 'A') {
        int16_t n = (vnum > 0) ? values[0] : 1;
        int32_t y = tg->curs_y - n;
        if(y < top_row) y = top_row;
        textgrid_move_to(tg, tg->curs_x, y);
    }
    else if(cmd == 'B') {
        int16_t n = (vnum > 0) ? values[0] : 1;
        int32_t y = tg->curs_y + n;
        if(y > bottom_row) y = bottom_row;
        textgrid_move_to(tg, tg->curs_x, y);
    }
    else if(cmd == 'D') {
        int16_t n = (vnum > 0) ? values[0] : 1;
        int32_t x = tg->curs_x - n;
        if(x < 0) x = 0;
        textgrid_move_to(tg, x, tg->curs_y);
    }
    else if(cmd == 'C') {
        int16_t n = (vnum > 0) ? values[0] : 1;
        int32_t x = tg->curs_x + n;
        if(x >= (int32_t)tg->cols) x = tg->cols - 1;
        textgrid_move_to(tg, x, tg->curs_y);
    }
    else if(cmd == 'E') {
        int16_t n = (vnum > 0) ? values[0] : 1;
        int32_t y = tg->curs_y + n;
        if(y > bottom_row) y = bottom_row;
        textgrid_move_to(tg, 0, y);
    }
    else if(cmd == 'F') {
        int16_t n = (vnum > 0) ? values[0] : 1;
        int32_t y = tg->curs_y - n;
        if(y < top_row) y = top_row;
        textgrid_move_to(tg, 0, y);
    }
    else if(cmd == 'G') {
        uint16_t x = (vnum > 0 && values[0] > 0) ? values[0] - 1 : 0;
        if(x >= tg->cols) x = tg->cols - 1;
        textgrid_move_to(tg, x, tg->curs_y);
    }
    else if(cmd == 'd') {
        uint16_t row = (vnum > 0 && values[0] > 0) ? values[0] - 1 : 0;
        if(row >= terminal->rows) row = terminal->rows - 1;
        textgrid_move_to(tg, tg->curs_x, row + top_row);
    }
    else if(cmd == 's') {
        terminal->curs_pos.x = tg->curs_x;
        terminal->curs_pos.y = tg->curs_y;
    }
    else if(cmd == 'u') {
        textgrid_move_to(tg, terminal->curs_pos.x, terminal->curs_pos.y);
    }
    else if(cmd == 'L') {
        if(tg->grid == NULL || tg->cols == 0) return;
        uint16_t n = (vnum > 0) ? values[0] : 1;
        int32_t s_bottom = (int32_t)eff_scroll_bottom + top_row;
        int32_t curs_abs_y = tg->curs_y;
        if(n > (uint16_t)(s_bottom - curs_abs_y + 1))
            n = s_bottom - curs_abs_y + 1;
        for(int32_t y = s_bottom; y >= curs_abs_y + n; y--) {
            for(uint16_t x = 0; x < tg->cols; x++)
                tg->grid[y * tg->cols + x] = tg->grid[(y - n) * tg->cols + x];
        }
        for(uint16_t i = 0; i < n; i++) {
            for(uint16_t x = 0; x < tg->cols; x++) {
                textchar_t tch = {0};
                tg->grid[(curs_abs_y + i) * tg->cols + x] = tch;
            }
        }
        textgrid_mark_dirty(tg, curs_abs_y, s_bottom + 1);
    }
    else if(cmd == 'M') {
        if(tg->grid == NULL || tg->cols == 0) return;
        uint16_t n = (vnum > 0) ? values[0] : 1;
        int32_t s_bottom = (int32_t)eff_scroll_bottom + top_row;
        int32_t curs_abs_y = tg->curs_y;
        if(n > (uint16_t)(s_bottom - curs_abs_y + 1))
            n = s_bottom - curs_abs_y + 1;
        for(int32_t y = curs_abs_y; y + n <= s_bottom; y++) {
            for(uint16_t x = 0; x < tg->cols; x++)
                tg->grid[y * tg->cols + x] = tg->grid[(y + n) * tg->cols + x];
        }
        for(int32_t y = s_bottom - n + 1; y <= s_bottom; y++) {
            if(y >= curs_abs_y) {
                for(uint16_t x = 0; x < tg->cols; x++) {
                    textchar_t tch = {0};
                    tg->grid[y * tg->cols + x] = tch;
                }
            }
        }
        textgrid_mark_dirty(tg, curs_abs_y, s_bottom + 1);
    }
    else if(cmd == 'P') {
        if(tg->grid == NULL || tg->cols == 0) return;
        uint16_t n = (vnum > 0) ? values[0] : 1;
        int32_t y = tg->curs_y;
        int32_t x = tg->curs_x;
        if(n > tg->cols - x) n = tg->cols - x;
        for(int32_t i = x; i < (int32_t)tg->cols - n; i++)
            tg->grid[y * tg->cols + i] = tg->grid[y * tg->cols + i + n];
        for(int32_t i = (int32_t)tg->cols - n; i < (int32_t)tg->cols; i++) {
            textchar_t tch = {0};
            tg->grid[y * tg->cols + i] = tch;
        }
        textgrid_mark_dirty(tg, y, y + 1);
    }
    else if(cmd == '@') {
        if(tg->grid == NULL || tg->cols == 0) return;
        uint16_t n = (vnum > 0) ? values[0] : 1;
        int32_t y = tg->curs_y;
        int32_t x = tg->curs_x;
        if(n > tg->cols - x) n = tg->cols - x;
        for(int32_t i = (int32_t)tg->cols - 1; i >= x + n; i--)
            tg->grid[y * tg->cols + i] = tg->grid[y * tg->cols + i - n];
        for(int32_t i = x; i < x + (int32_t)n; i++) {
            textchar_t tch = {0};
            tg->grid[y * tg->cols + i] = tch;
        }
        textgrid_mark_dirty(tg, y, y + 1);
    }
    else if(cmd == 'X') {
        if(tg->grid == NULL || tg->cols == 0) return;
        uint16_t n = (vnum > 0) ? values[0] : 1;
        for(uint16_t i = 0; i < n; i++) {
            uint16_t x = tg->curs_x + i;
            if(x >= tg->cols) break;
            textchar_t tch = {0};
            tg->grid[tg->curs_y * tg->cols + x] = tch;
        }
        textgrid_mark_dirty(tg, tg->curs_y, tg->curs_y + 1);
    }
    else if(cmd == 'S') {
        if(tg->grid == NULL || tg->cols == 0) return;
        uint16_t n = (vnum > 0) ? values[0] : 1;
        int32_t s_top = (int32_t)eff_scroll_top + top_row;
        int32_t s_bottom = (int32_t)eff_scroll_bottom + top_row;
        uint32_t region_size = s_bottom - s_top + 1;
        if(n >= region_size) {
            for(int32_t y = s_top; y <= s_bottom; y++)
                for(uint16_t x = 0; x < tg->cols; x++) {
                    textchar_t tch = {0};
                    tg->grid[y * tg->cols + x] = tch;
                }
        } else {
            for(int32_t y = s_top; y + n <= s_bottom; y++)
                for(uint16_t x = 0; x < tg->cols; x++)
                    tg->grid[y * tg->cols + x] = tg->grid[(y + n) * tg->cols + x];
            for(int32_t y = s_bottom - n + 1; y <= s_bottom; y++)
                for(uint16_t x = 0; x < tg->cols; x++) {
                    textchar_t tch = {0};
                    tg->grid[y * tg->cols + x] = tch;
                }
        }
        textgrid_mark_dirty(tg, s_top, s_bottom + 1);
    }
    else if(cmd == 'T') {
        if(tg->grid == NULL || tg->cols == 0) return;
        uint16_t n = (vnum > 0) ? values[0] : 1;
        int32_t s_top = (int32_t)eff_scroll_top + top_row;
        int32_t s_bottom = (int32_t)eff_scroll_bottom + top_row;
        uint32_t region_size = s_bottom - s_top + 1;
        if(n >= region_size) {
            for(int32_t y = s_top; y <= s_bottom; y++)
                for(uint16_t x = 0; x < tg->cols; x++) {
                    textchar_t tch = {0};
                    tg->grid[y * tg->cols + x] = tch;
                }
        } else {
            for(int32_t y = s_bottom; y >= s_top + (int32_t)n; y--)
                for(uint16_t x = 0; x < tg->cols; x++)
                    tg->grid[y * tg->cols + x] = tg->grid[(y - n) * tg->cols + x];
            for(int32_t y = s_top; y < s_top + (int32_t)n; y++)
                for(uint16_t x = 0; x < tg->cols; x++) {
                    textchar_t tch = {0};
                    tg->grid[y * tg->cols + x] = tch;
                }
        }
        textgrid_mark_dirty(tg, s_top, s_bottom + 1);
    }
    else if(cmd == 'r') {
        uint32_t top = (vnum >= 1 && values[0] > 0) ? values[0] - 1 : 0;
        uint32_t bottom = (vnum >= 2 && values[1] > 0) ? (uint32_t)(values[1] - 1) : (terminal->rows - 1);
        if(top < bottom && bottom < terminal->rows) {
            terminal->scroll_top = top;
            terminal->scroll_bottom = bottom;
        } else {
            terminal->scroll_top = 0;
            terminal->scroll_bottom = UINT32_MAX;
        }
        textgrid_move_to(tg, 0, top_row);
    }
    else if(cmd == 'n') {
        if(terminal->output_callback == NULL)
            return;
        if(vnum > 0 && values[0] == 6) {
            int row = tg->curs_y - top_row + 1;
            int col = tg->curs_x + 1;
            if(row < 1) row = 1;
            if(col < 1) col = 1;
            char resp[32];
            snprintf(resp, sizeof(resp), "\e[%d;%dR", row, col);
            terminal->output_callback(terminal->output_callback_arg, resp, strlen(resp));
        }
        else if(vnum > 0 && values[0] == 5) {
            terminal->output_callback(terminal->output_callback_arg, "\e[0n", 4);
        }
    }
}

static uint32_t do_esc_cmd(gterminal_t* terminal, UNICODE16* uni, uint32_t from, uint32_t size) {
    UNICODE16 c = uni[from];
    if(c == 0)
        return from;

    from++;
    if(from >= size || c != '[')
        return from;

    uint16_t values[8] = { 0 };
    uint8_t vnum = 0;
    bool private_mode = false;
    c = uni[from++];
    if(from > size || c == 0)
        return from;
    
    while(true) {
        if(c == '?') {
            private_mode = true;
            c = uni[from++];
            if(from > size || c == 0)
                return from;
            continue;
        }
        else if((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
            run_esc_cmd(terminal, c, values, vnum, private_mode);
            from--;
            break;
        }
        else if(c >= '0' && c <= '9') {
            char vstr[4] = {0};
            memset(vstr, 0, 4);
            vstr[0] = c;
            for(uint8_t i=1; i< 4; i++) {
                c = uni[from++];
                if(from > size || c == 0)
                    return from;
                if(c < '0' || c > '9') {
                    if(vnum < 7) {
                        values[vnum] = atoi(vstr);
                        vnum++;
                    }
                    break;
                }
                vstr[i] = c;
            }

            if(c == ';') {
                c = uni[from++];
                if(from >= size || c == 0)
                    return from;
            }
        }
        else {
            from--;
            break;
        }
    }
    return from;
}

void gterminal_init(gterminal_t* terminal) {
    if(terminal == NULL)
        return;
    memset(terminal, 0, sizeof(gterminal_t));
    terminal->textgrid = textgrid_new();
    /* Default to an opaque background: gterminal_draw_char folds this into
     * every cell's bg alpha and raw-writes it with graph_set, so a zeroed
     * (fully transparent) default punches alpha-0 holes into the canvas -
     * invisible under the opaque composite path, but xserverd alpha-blends
     * the rounded-frame edge bands (frame_cuts_ws), letting the desktop
     * bleed through the first/last character columns. Apps that want a
     * translucent terminal set it explicitly via config (xterm uses 128). */
    terminal->transparent = 0xff;
    terminal->show_curs = true;
    terminal->flash_show = true;
    terminal->scroll_top = 0;
    terminal->scroll_bottom = UINT32_MAX;
    terminal->full_dirty = true;
    terminal->curs_drawn_row = -1;
    terminal->painted_shift_total = 0;
}

void gterminal_close(gterminal_t* terminal) {
    if(terminal == NULL)
        return;
    if(terminal->font != NULL) {
        font_free(terminal->font);
        terminal->font = NULL;
    }
    if(terminal->textgrid) {
        textgrid_free(terminal->textgrid);
        terminal->textgrid = NULL;
    }
}

bool gterminal_scroll(gterminal_t* terminal, int direction) {
    if(terminal == NULL || terminal->textgrid == NULL)
        return false;
    int32_t old_offset = terminal->scroll_offset;
    if(direction == 0)
        terminal->scroll_offset = 0;
    else if(direction < 0)
        terminal->scroll_offset -= terminal->rows / 4;
    else
        terminal->scroll_offset += terminal->rows / 4;

    if(terminal->scroll_offset > 0)
        terminal->scroll_offset = 0;
    else if(abs(terminal->scroll_offset) >= terminal->textgrid_start_row)
        terminal->scroll_offset = -terminal->textgrid_start_row;

    if(terminal->scroll_offset != old_offset)
        return true;
    return false;
}

/* Synthesize block elements (U+2580..U+2593) and single-line box drawing
 * (U+2500..U+253C) as filled rects/lines: console fonts typically lack
 * these glyphs, which otherwise render blank (installer progress bars).
 * Returns true when the cell was drawn without a font glyph. */
static bool draw_block_char(graph_t* g, int chx, int chy,
        uint32_t chw, uint32_t chh, UNICODE16 c, uint32_t fg) {
    uint32_t mx = chx + chw / 2, my = chy + chh / 2;
    switch(c) {
    case 0x2588: /* full block */
        graph_fill_rect(g, chx, chy, chw, chh, fg);
        return true;
    case 0x2580: /* upper half */
        graph_fill_rect(g, chx, chy, chw, chh / 2, fg);
        return true;
    case 0x2584: /* lower half */
        graph_fill_rect(g, chx, chy + chh / 2, chw, chh - chh / 2, fg);
        return true;
    case 0x258C: /* left half */
        graph_fill_rect(g, chx, chy, chw / 2, chh, fg);
        return true;
    case 0x2590: /* right half */
        graph_fill_rect(g, chx + chw / 2, chy, chw - chw / 2, chh, fg);
        return true;
    case 0x2591: /* light shade: sparse dots */
        for(uint32_t y = 0; y < chh; y += 3)
            for(uint32_t x = (y / 3) % 2; x < chw; x += 3)
                graph_fill_rect(g, chx + x, chy + y, 1, 1, fg);
        return true;
    case 0x2592: /* medium shade: 2px checker */
        for(uint32_t y = 0; y < chh; y += 2)
            for(uint32_t x = ((y / 2) % 2) * 2; x < chw; x += 4)
                graph_fill_rect(g, chx + x, chy + y, 2, 2, fg);
        return true;
    case 0x2593: /* dark shade: near-solid */
        graph_fill_rect(g, chx, chy, chw, chh, fg);
        return true;
    case 0x2500: case 0x2501: /* horizontal */
        graph_line(g, chx, my, chx + chw, my, fg);
        return true;
    case 0x2502: case 0x2503: /* vertical */
        graph_line(g, mx, chy, mx, chy + chh, fg);
        return true;
    case 0x250C: /* down+right */
        graph_line(g, mx, my, mx, chy + chh, fg);
        graph_line(g, mx, my, chx + chw, my, fg);
        return true;
    case 0x2510: /* down+left */
        graph_line(g, mx, my, mx, chy + chh, fg);
        graph_line(g, chx, my, mx, my, fg);
        return true;
    case 0x2514: /* up+right */
        graph_line(g, mx, chy, mx, my, fg);
        graph_line(g, mx, my, chx + chw, my, fg);
        return true;
    case 0x2518: /* up+left */
        graph_line(g, mx, chy, mx, my, fg);
        graph_line(g, chx, my, mx, my, fg);
        return true;
    case 0x251C: /* up+down+right */
        graph_line(g, mx, chy, mx, chy + chh, fg);
        graph_line(g, mx, my, chx + chw, my, fg);
        return true;
    case 0x2524: /* up+down+left */
        graph_line(g, mx, chy, mx, chy + chh, fg);
        graph_line(g, chx, my, mx, my, fg);
        return true;
    case 0x252C: /* down+left+right */
        graph_line(g, chx, my, chx + chw, my, fg);
        graph_line(g, mx, my, mx, chy + chh, fg);
        return true;
    case 0x2534: /* up+left+right */
        graph_line(g, chx, my, chx + chw, my, fg);
        graph_line(g, mx, chy, mx, my, fg);
        return true;
    case 0x253C: /* cross */
        graph_line(g, chx, my, chx + chw, my, fg);
        graph_line(g, mx, chy, mx, chy + chh, fg);
        return true;
    default:
        break;
    }
    if(c >= 0x2589 && c <= 0x258F) { /* left n/8 blocks */
        uint32_t w = chw * (8u - (uint32_t)(c - 0x2588)) / 8u;
        graph_fill_rect(g, chx, chy, w, chh, fg);
        return true;
    }
    return false;
}

static void gterminal_draw_char(graph_t* g,
        textchar_t* tch,
        int chx, int chy,
        uint32_t chw, uint32_t chh,
        int32_t row, int32_t col,
        void*p) {
    gterminal_t* terminal = (gterminal_t*)p;
    uint32_t fg = tch->color, bg = tch->bg_color;
    bool reverse = (tch->state & TERM_STATE_REVERSE) != 0;

    if(fg == 0)
        fg = terminal->fg_color;
    if(bg == 0)
        bg = terminal->bg_color;

    if(reverse) {
        uint32_t tmp_c = fg;
        fg = bg;
        bg = tmp_c;
        /* A reversed cell must stay legible on a transparent theme: paint
         * the band solid with the foreground colour and draw the glyph in
         * the (possibly unset) background colour, like tty0 does. */
        bg = (bg & 0x00ffffff) | 0xff000000;
    }
    else {
        bg = (bg & 0x00ffffff) | (terminal->transparent  << 24);
    }
    fg = (fg & 0x00ffffff) | 0xff000000;

    /* Selection highlight wins over SGR colours: glyph in the terminal
     * background colour on a solid foreground-coloured band, so it stays
     * legible on translucent themes. */
    if(terminal->selection.visible && cell_in_selection(terminal, row, col)) {
        fg = (terminal->bg_color & 0x00ffffff) | 0xff000000;
        bg = (terminal->fg_color & 0x00ffffff) | 0xff000000;
    }

    if(bg != 0 && bg != terminal->bg_color) {
        /* The console background already laid terminal->bg_color into the
         * canvas this repaint (full rect on full repaints, the dirty band
         * on partial ones), so cells at the terminal colour need no fill.
         * Source-over blending the same translucent colour on top of it
         * would stack the alpha (text rows end up darker than empty rows),
         * so translucent backs are written raw. Opaque backs (SGR/reverse)
         * keep the normal fill path. */
        if(color_a(bg) == 0xff)
            graph_fill_rect(g, chx, chy, chw, chh, bg);
        else
            graph_set(g, chx, chy, chw, chh, bg);
    }
    
    if((tch->state & TERM_STATE_HIDE) == 0 && tch->c >= 27) {
        if((tch->state & TERM_STATE_FLASH) != 0 && !terminal->flash_show) {
            // Flash mode: hide character when flash_show is false
        } else {
            if((tch->state & TERM_STATE_UNDERLINE) != 0)
                graph_line(g, chx, chy+chh-1, chx+chw,  chy+chh-1, fg);

            /* spaces have no ink: skip the glyph lookup/render entirely
             * (underlined spaces still drew their line above) */
            if(tch->c != ' ') {
                if(!draw_block_char(g, chx, chy, chw, chh, tch->c, fg)) {
                    graph_draw_char_font_fixed(g, chx, chy, tch->c,
                            terminal->font, terminal->font_size, fg, chw, 0);
                    if((tch->state & TERM_STATE_HIGH_LIGHT) != 0)
                        graph_draw_char_font_fixed(g, chx+1, chy, tch->c,
                                terminal->font, terminal->font_size, fg, chw, 0);
                }
            }
        }
    }
}

/* Absolute grid row the cursor bar is painted on, mirroring get_pos's
 * clamping (the bar lands on the top visible row when the cursor scrolled
 * above the view); -1 when there is no addressable cursor cell. */
static int32_t cursor_drawn_row(gterminal_t* terminal) {
    textgrid_t* tg = terminal->textgrid;
    if(tg == NULL || tg->grid == NULL || tg->cols == 0 || tg->rows == 0)
        return -1;
    uint32_t at = (uint32_t)tg->curs_x + (uint32_t)tg->curs_y * tg->cols;
    uint32_t total = tg->total_rows * tg->cols;
    if(total == 0 || at >= total)
        return -1;
    int32_t row = tg->curs_y;
    if(row < terminal->textgrid_start_row)
        row = terminal->textgrid_start_row;
    if(tg->grid[at].c == '\n')
        row++;
    return row;
}

static void save_view(gterminal_t* terminal) {
    gterm_view_t* v = &terminal->last_view;
    v->fg_color = terminal->fg_color;
    v->bg_color = terminal->bg_color;
    v->transparent = terminal->transparent;
    v->font = terminal->font;
    v->font_size = terminal->font_size;
    v->rows = terminal->rows;
    v->cols = terminal->cols;
    v->char_w = terminal->char_w;
    v->char_h = terminal->char_h;
    v->textgrid_start_row = terminal->textgrid_start_row;
    v->scroll_offset = terminal->scroll_offset;
    v->show_curs = terminal->show_curs;
    v->flash_show = terminal->flash_show;
    v->selection = terminal->selection;
    terminal->last_view_valid = true;
    terminal->full_dirty = false;
    terminal->painted_shift_total = terminal->textgrid->shift_total;
}

void gterminal_invalidate(gterminal_t* terminal) {
    if(terminal == NULL)
        return;
    terminal->full_dirty = true;
}

/* Everything besides the view anchor (start row / scroll offset) that
 * affects the painted output. An anchor move alone can be handled by a
 * canvas scroll instead of a full repaint. */
static bool view_state_changed(gterminal_t* terminal) {
    const gterm_view_t* v = &terminal->last_view;
    if(v->fg_color != terminal->fg_color ||
            v->bg_color != terminal->bg_color ||
            v->transparent != terminal->transparent ||
            v->font != terminal->font ||
            v->font_size != terminal->font_size ||
            v->rows != terminal->rows ||
            v->cols != terminal->cols ||
            v->char_w != terminal->char_w ||
            v->char_h != terminal->char_h ||
            v->show_curs != terminal->show_curs)
        return true;
    if(memcmp(&v->selection, &terminal->selection, sizeof(gterm_selection_t)) != 0)
        return true;
    /* the blink phase affects more than the cursor row only when some
     * cell actually uses SGR flash */
    if(v->flash_show != terminal->flash_show && terminal->ever_flash)
        return true;
    return false;
}

/* Rows the painted content moved up on screen since the last paint: the
 * view anchor advance plus any scrollback shift. A value in (0, rows)
 * means the canvas can be scrolled with an overlap-safe self-blit and
 * only the exposed band repainted; 0 means a full repaint is required.
 * Selection rows are absolute and do not follow a scrollback shift, so
 * a visible selection always falls back to the full path. */
static int32_t scroll_delta(gterminal_t* terminal, int32_t first) {
    if(terminal->full_dirty) return 0;
    if(!terminal->last_view_valid) return 0;
    if(terminal->selection.visible) return 0;
    if(terminal->textgrid->dirty_end == INT32_MAX) return 0;
    if(view_state_changed(terminal)) return 0;
    int32_t first_old = terminal->last_view.textgrid_start_row +
        terminal->last_view.scroll_offset;
    if(first_old < 0)
        first_old = 0;
    int32_t delta = (first - first_old) +
        (int32_t)(terminal->textgrid->shift_total - terminal->painted_shift_total);
    if(delta <= 0) return 0;
    if(terminal->rows == 0 || delta >= (int32_t)terminal->rows) return 0;
    return delta;
}

bool gterminal_full_repaint_pending(gterminal_t* terminal) {
    if(terminal == NULL || terminal->textgrid == NULL)
        return true;
    if(terminal->full_dirty || !terminal->last_view_valid) {
        return true;
    }
    if(terminal->textgrid->dirty_end == INT32_MAX)
        return true;
    if(view_state_changed(terminal))
        return true;
    if(terminal->last_view.textgrid_start_row != terminal->textgrid_start_row ||
            terminal->last_view.scroll_offset != terminal->scroll_offset) {
        /* the view anchor moved: a canvas scroll covers it incrementally
         * when the content shift stays within one viewport */
        int32_t first = terminal->textgrid_start_row + terminal->scroll_offset;
        if(first < 0)
            first = 0;
        if(scroll_delta(terminal, first) == 0)
            return true;
    }
    return false;
}

/* Repaint decision shared by gterminal_paint and gterminal_damage_band
 * so the damage a widget reports always covers what the paint touches. */
typedef struct {
    bool full;      /* whole viewport repaints; caller laid the background */
    bool empty;     /* nothing visible changed */
    int32_t lo, hi; /* absolute grid rows to repaint */
    int32_t scroll; /* canvas rows to blit up first (0 = none) */
} gterm_paint_plan_t;

static gterm_paint_plan_t paint_plan(gterminal_t* terminal, int h) {
    gterm_paint_plan_t plan;
    plan.full = true;
    plan.empty = false;
    plan.scroll = 0;

    textgrid_t* tg = terminal->textgrid;
    int32_t chh = (int32_t)terminal->char_h;
    /* Align the painted/scrolled viewport to the bottom of the last FULL
     * character row. The widget height can carry a sub-row remainder; if it
     * took part in the scroll self-blit, that partial bottom row would be
     * moved up into view while the grid-aligned exposed band never covers it,
     * leaving a sliver of the old row (ghost text). The remainder is a
     * background-only strip handled by gterminal_paint. */
    int32_t ah = (int32_t)terminal->rows * chh;
    if(ah > 0 && ah < h)
        h = ah;
    int32_t first = terminal->textgrid_start_row + terminal->scroll_offset;
    if(first < 0)
        first = 0;
    int32_t view_end = first + (h + chh - 1) / chh;
    plan.lo = first;
    plan.hi = view_end;

    if(gterminal_full_repaint_pending(terminal))
        return plan;

    bool curs_on = terminal->char_h > 4 && terminal->flash_show &&
        terminal->show_curs && terminal->scroll_offset == 0;
    int32_t cur_row = cursor_drawn_row(terminal);
    if(cur_row < 0)
        cur_row = first;   /* get_pos falls back to the top-left cell */

    int32_t delta = scroll_delta(terminal, first);
    int32_t shift_diff = (int32_t)(tg->shift_total - terminal->painted_shift_total);
    plan.full = false;
    if(delta > 0) {
        /* scroll the kept rows up, repaint the exposed bottom band */
        plan.scroll = delta;
        plan.lo = view_end - delta;
        plan.hi = view_end;
    }
    else {
        /* repaint only the union of the changed rows and both cursor rows
         * (the bar must be erased from the row it left) */
        plan.lo = INT32_MAX;
        plan.hi = -1;
    }

    if(tg->dirty_start < tg->dirty_end) {
        if(tg->dirty_start < plan.lo) plan.lo = tg->dirty_start;
        if(tg->dirty_end > plan.hi) plan.hi = tg->dirty_end;
    }
    if(terminal->curs_drawn_row >= 0) {
        /* the old bar row follows the content through a scrollback shift */
        int32_t r = terminal->curs_drawn_row - shift_diff;
        if(r < plan.lo) plan.lo = r;
        if(r + 1 > plan.hi) plan.hi = r + 1;
    }
    if(curs_on) {
        if(cur_row < plan.lo) plan.lo = cur_row;
        if(cur_row + 1 > plan.hi) plan.hi = cur_row + 1;
    }
    if(plan.lo < first) plan.lo = first;
    if(plan.hi > view_end) plan.hi = view_end;
    if(plan.lo >= plan.hi)
        plan.empty = true;
    return plan;
}

void gterminal_paint(gterminal_t* terminal, graph_t* g, int x, int y, int w, int h) {
    if(terminal == NULL || terminal->textgrid == NULL ||
            terminal->font == NULL ||
            terminal->textgrid->grid == NULL ||
            terminal->textgrid->cols == 0 || terminal->textgrid->rows == 0 ||
            terminal->char_h == 0 || w <= 0 || h <= 0) {
        return;
    }
    textgrid_t* tg = terminal->textgrid;
    int32_t chh = (int32_t)terminal->char_h;
    int32_t first = terminal->textgrid_start_row + terminal->scroll_offset;
    if(first < 0)
        first = 0;

    bool curs_on = terminal->char_h > 4 && terminal->flash_show &&
        terminal->show_curs && terminal->scroll_offset == 0;
    int32_t cur_row = cursor_drawn_row(terminal);
    if(cur_row < 0)
        cur_row = first;   /* get_pos falls back to the top-left cell */

    gterm_paint_plan_t plan = paint_plan(terminal, h);
    if(plan.empty) {
        /* nothing visible changed (idle blink with the cursor hidden,
         * or output below a scrolled-back view) */
        textgrid_clean_dirty(tg);
        terminal->curs_drawn_row = curs_on ? cur_row : -1;
        save_view(terminal);
        return;
    }

    int32_t lo = plan.lo;
    int32_t hi = plan.hi;
    /* scroll/paint only the full-row viewport; the sub-row remainder of the
     * widget height is a background strip, never part of the self-blit */
    int32_t ah = (int32_t)terminal->rows * chh;
    if(ah <= 0 || ah > h)
        ah = h;
    if(plan.scroll > 0) {
        /* move the kept rows up in one overlap-safe self-blit instead of
         * repainting every glyph; only the exposed band below is redrawn */
        int32_t move_h = ah - plan.scroll * chh;
        if(move_h > 0)
            graph_blt(g, x, y + plan.scroll * chh, w, move_h,
                    g, x, y, w, move_h);
    }
    if(!plan.full) {
        graph_set(g, x, y + (lo - first) * chh, w, (hi - lo) * chh,
                terminal->bg_color);
    }
    if(h > ah)
        graph_set(g, x, y + ah, w, h - ah, terminal->bg_color);

    int32_t paint_end = hi > (int32_t)tg->rows ? (int32_t)tg->rows : hi;
    if(lo < paint_end) {
        textgrid_paint(g, tg,
                gterminal_draw_char, terminal,
                lo, terminal->char_h,
                x, y + (lo - first) * chh,
                w, (uint32_t)(paint_end - lo) * terminal->char_h);
    }
    draw_curs(terminal, g, x, y, w, ah);

    if(plan.full || (tg->dirty_start >= lo && tg->dirty_end <= hi))
        textgrid_clean_dirty(tg);
    terminal->curs_drawn_row = curs_on ? cur_row : -1;
    save_view(terminal);
}

bool gterminal_damage_band(gterminal_t* terminal, int h, int32_t* y, int32_t* bh) {
    if(terminal == NULL || terminal->textgrid == NULL ||
            terminal->font == NULL ||
            terminal->textgrid->grid == NULL ||
            terminal->textgrid->cols == 0 || terminal->textgrid->rows == 0 ||
            terminal->char_h == 0 || h <= 0) {
        return false;
    }
    gterm_paint_plan_t plan = paint_plan(terminal, h);
    if(plan.full || plan.empty || plan.scroll > 0) {
        /* full repaints need the whole rect; a scroll moves every kept row
         * on screen, so the whole rect changes too */
        return false;
    }
    int32_t chh = (int32_t)terminal->char_h;
    int32_t first = terminal->textgrid_start_row + terminal->scroll_offset;
    if(first < 0)
        first = 0;
    *y = (plan.lo - first) * chh;
    *bh = (plan.hi - plan.lo) * chh;
    return true;
}

#define ESC_BUF_CAP ((uint16_t)(sizeof(((gterminal_t*)0)->esc_buf) / sizeof(((gterminal_t*)0)->esc_buf[0])))

/* Map DEC alternate-charset (line-drawing) codes onto ASCII fallbacks so box
 * drawing stays legible on fonts that lack box glyphs. */
static UNICODE16 acs_to_ascii(UNICODE16 c) {
    switch(c) {
    case 'q': return '-';                       /* horizontal line */
    case 'x': return '|';                       /* vertical line   */
    case 'l': case 'k': case 'm': case 'j':     /* corners         */
    case 't': case 'u': case 'v': case 'w':     /* tees            */
    case 'n': return '+';                       /* plus            */
    default:  return c;
    }
}

void gterminal_put(gterminal_t* terminal, const char* buf, int size) {
    if(terminal == NULL || terminal->textgrid == NULL || buf == NULL || size <= 0)
        return;
    uint16_t* unicode = (uint16_t*)malloc((size+1)*2);
    if(!unicode)
        return;
    size = utf82unicode((unsigned char*)buf, size, unicode);

    for(int i = 0; i < size; i++) {
        UNICODE16 c = unicode[i];
        if(c == 0)
            break;
        
        if(c == ESC_CMD) {
            terminal->in_esc = true;
            terminal->esc_size = 0;
            continue;
        }
        //else
            //slog("put %d, %d, (%c)\n", size, i, c);

        if(terminal->in_esc) {
            /* Drop overlong escape sequences instead of corrupting memory. */
            if(terminal->esc_size >= ESC_BUF_CAP) {
                terminal->esc_size = 0;
                terminal->in_esc = false;
                continue;
            }
            terminal->esc_buf[terminal->esc_size] = c;
            terminal->esc_size++;
            /* charset designators ESC ( X / ESC ) X are exactly two bytes and
             * are not letter-terminated; act as soon as both have arrived. */
            if(terminal->esc_size == 2 &&
               (terminal->esc_buf[0] == '(' || terminal->esc_buf[0] == ')')) {
                if(terminal->esc_buf[0] == '(')
                    terminal->alt_charset = (terminal->esc_buf[1] == '0');
                terminal->esc_size = 0;
                terminal->in_esc = false;
                continue;
            }
            if((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
                do_esc_cmd(terminal, terminal->esc_buf, 0, terminal->esc_size);
                terminal->esc_size = 0;
                terminal->in_esc = false;
            }
            continue;
        }

        /* CR and LF are cursor moves, not printable cells.  Storing them in
         * the grid (as textgrid_push does for unknown chars) leaves landmines:
         * the next char pushed next to a stored CR/LF clears the rest of the
         * row and slips in an extra newline, which is how curses' cheap
         * CR/LF cursor moves turned into blank rows and lost title bands. */
        if(c == '\r') {
            textgrid_move_to(terminal->textgrid, 0, terminal->textgrid->curs_y);
            continue;
        }
        if(c == '\n' || c == '\v' || c == '\f') {
            textgrid_t* tg = terminal->textgrid;
            if(tg->rows == 0) {
                textchar_t blank = {0};
                textgrid_put(tg, 0, 0, &blank);
            }
            textgrid_move_to(tg, 0, tg->curs_y + 1);
            continue;
        }
        if(c == '\a')
            continue;                       /* bell: never a cell, never a move */
        if(c == '\b') {
            /* cursor left only; erasing (like textgrid_push does for the
             * CONSOLE_LEFT key) would eat glyphs on overstrike sequences */
            textgrid_t* tg = terminal->textgrid;
            if(tg->curs_x > 0)
                textgrid_move_to(tg, tg->curs_x - 1, tg->curs_y);
            continue;
        }
        if(c == '\t') {
            textgrid_t* tg = terminal->textgrid;
            uint32_t nx = (tg->curs_x + 8) & ~(uint32_t)7;
            if(nx >= tg->cols)
                nx = tg->cols - 1;
            textgrid_move_to(tg, (int32_t)nx, tg->curs_y);
            continue;
        }

        textchar_t tch;
        tch.c = terminal->alt_charset ? acs_to_ascii(c) : c;
        if(terminal->term_conf.set == 0) {
            terminal->term_conf.fg_color = 0;
            terminal->term_conf.bg_color = 0;
            terminal->term_conf.state = 0;
        }
        tch.bg_color = terminal->term_conf.bg_color;
        tch.color = terminal->term_conf.fg_color;
        tch.state = terminal->term_conf.state;
        if(tch.state & TERM_STATE_FLASH)
            terminal->ever_flash = true;
        if(textgrid_push(terminal->textgrid, &tch) != 0)
            break;
    }

    free(unicode);
    int32_t start_row = (int32_t)terminal->textgrid->rows - (int32_t)terminal->rows;
    terminal->textgrid_start_row = start_row < 0 ? 0:start_row;
}

void gterminal_flash(gterminal_t* terminal) {
    if(terminal == NULL)
        return;
    terminal->flash_show = !terminal->flash_show;
}

void gterminal_set_max_rows(gterminal_t* terminal, uint32_t max_rows) {
    if(terminal == NULL || terminal->textgrid == NULL)
        return;
    textgrid_set_max_rows(terminal->textgrid, max_rows);
}

void gterminal_resize(gterminal_t* terminal, uint32_t gw, uint32_t gh) {
    if(terminal == NULL || terminal->textgrid == NULL || terminal->font == NULL)
        return;
    int32_t font_w = font_get_width(terminal->font, terminal->font_size);
    if(font_w <= 0 || (uint32_t)font_w >= terminal->font_size) {
        uint32_t fw = 0;
        font_char_size('M', terminal->font, terminal->font_size, &fw, NULL);
        font_w = (int32_t)fw;
    }
    font_w += terminal->char_space;

    int32_t font_h = font_get_height(terminal->font, terminal->font_size);
    font_h += terminal->line_space;
    if(font_w == 0 || font_h == 0)
        return;

    uint32_t old_rows = terminal->rows;
    uint32_t old_cols = terminal->cols;

    terminal->char_w = font_w;
    terminal->char_h = font_h;
    terminal->rows = gh / font_h;
    terminal->cols = gw / font_w;

    /* A selection computed against the old grid geometry would point at
     * arbitrary cells after the reflow; drop it. */
    if(terminal->rows != old_rows || terminal->cols != old_cols)
        terminal->selection.visible = false;

    if(textgrid_reset(terminal->textgrid, terminal->cols) != 0) {
        /* reflow allocation failed: keep the geometry matching the stored
         * grid so the view never points past the cells */
        terminal->rows = old_rows;
        terminal->cols = old_cols;
    }
    terminal->scroll_top = 0;
    terminal->scroll_bottom = UINT32_MAX;
    int32_t start_row = (int32_t)terminal->textgrid->rows - (int32_t)terminal->rows;
    terminal->textgrid_start_row = start_row < 0 ? 0:start_row;

    /* The view anchor was clamped against the old geometry; re-clamp it so a
     * resize can never leave scroll_offset pointing past the history. */
    if(terminal->scroll_offset > 0)
        terminal->scroll_offset = 0;
    else if(-terminal->scroll_offset > terminal->textgrid_start_row)
        terminal->scroll_offset = -terminal->textgrid_start_row;
}

#ifdef __cplusplus
}
#endif
