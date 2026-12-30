#include <stdbool.h>

#include "touch_gesture.h"

/* States:
 *
 *   GS_IDLE    nothing down
 *   GS_PENDING one finger down, LEFT not yet committed: a quick lift is a
 *              click, movement past the tap radius commits a drag, and a
 *              second finger re-routes the press into a two-finger gesture
 *   GS_LEFT    one finger down, LEFT committed (drag / hold)
 *   GS_TWO     two fingers down: midpoint movement emits scroll notches; a
 *              release without scrolling and near the start point is a
 *              right click
 *   GS_REST    a two-finger gesture ended with a finger still down; the
 *              leftover contact is suppressed until every finger lifts so
 *              staggered finger lifts never produce a phantom click */
enum {
    GS_IDLE = 0,
    GS_PENDING,
    GS_LEFT,
    GS_TWO,
    GS_REST,
    GS_THREE,
    GS_THREE_REST,
    GS_FOUR,
    GS_FOUR_REST,
};

static unsigned _state = GS_IDLE;
static uint16_t _px, _py;          /* tracked contact position */
static uint16_t _down_x, _down_y;  /* pending press start position */
static uint64_t _pending_ms;
static uint8_t _two_ids[2];        /* contacts driving the two-finger gesture */
static uint16_t _two_mid_x, _two_mid_y;   /* current midpoint */
static uint16_t _two_prev_x, _two_prev_y; /* midpoint of previous frame */
static uint16_t _two_start_x, _two_start_y; /* midpoint at gesture start */
static int32_t _scroll_acc;        /* undrained vertical travel, + is down */
static int32_t _scroll_acc_x;      /* undrained horizontal travel, + is right */
static bool _two_scrolled;
static uint32_t _two_dist_prev;
static int32_t _two_pinch_acc;
static bool _two_pinched;
static uint16_t _three_mid_x, _three_mid_y;
static uint16_t _three_prev_x, _three_prev_y;
static uint16_t _three_start_x, _three_start_y;
static uint8_t _three_ids[3];
static int32_t _three_scroll_acc, _three_scroll_acc_x;
static bool _three_scrolled;
static uint16_t _four_mid_x, _four_mid_y;
static uint16_t _four_start_x, _four_start_y;
static uint8_t _four_ids[4];
static bool _four_swiped;

static uint32_t gesture_isqrt(uint32_t v) {
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > v)
        bit >>= 2;
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

static uint32_t two_dist(const gesture_contact_t* a, const gesture_contact_t* b) {
    int32_t dx = (int32_t)a->x - (int32_t)b->x;
    int32_t dy = (int32_t)a->y - (int32_t)b->y;
    return gesture_isqrt((uint32_t)(dx * dx + dy * dy));
}

static void four_mid(const gesture_frame_t* frame, uint16_t* x, uint16_t* y) {
    uint32_t sx = 0, sy = 0;
    unsigned n = frame->count < 4 ? frame->count : 4;
    for (unsigned i = 0; i < n; i++) {
        sx += frame->contacts[i].x;
        sy += frame->contacts[i].y;
    }
    *x = (uint16_t)(sx / (n ? n : 1));
    *y = (uint16_t)(sy / (n ? n : 1));
}

static void four_reanchor(const gesture_frame_t* frame) {
    four_mid(frame, &_four_mid_x, &_four_mid_y);
    unsigned n = frame->count < 4 ? frame->count : 4;
    for (unsigned i = 0; i < 4; i++)
        _four_ids[i] = i < n ? frame->contacts[i].id : 0xff;
}

static void four_anchor(const gesture_frame_t* frame) {
    four_reanchor(frame);
    _four_start_x = _four_mid_x;
    _four_start_y = _four_mid_y;
    _four_swiped = false;
}

static bool four_track(const gesture_frame_t* frame) {
    const gesture_contact_t* found[4] = { NULL, NULL, NULL, NULL };
    for (unsigned i = 0; i < frame->count; i++) {
        for (unsigned j = 0; j < 4; j++) {
            if (found[j] == NULL && frame->contacts[i].id == _four_ids[j])
                found[j] = &frame->contacts[i];
        }
    }
    if (!found[0] || !found[1] || !found[2] || !found[3]) {
        four_reanchor(frame);
        return false;
    }
    uint32_t sx = (uint32_t)found[0]->x + found[1]->x + found[2]->x + found[3]->x;
    uint32_t sy = (uint32_t)found[0]->y + found[1]->y + found[2]->y + found[3]->y;
    _four_mid_x = (uint16_t)(sx / 4U);
    _four_mid_y = (uint16_t)(sy / 4U);
    return true;
}

static void three_mid(const gesture_frame_t* frame, uint16_t* x, uint16_t* y) {
    uint32_t sx = 0, sy = 0;
    unsigned n = frame->count < 3 ? frame->count : 3;
    for (unsigned i = 0; i < n; i++) {
        sx += frame->contacts[i].x;
        sy += frame->contacts[i].y;
    }
    *x = (uint16_t)(sx / (n ? n : 1));
    *y = (uint16_t)(sy / (n ? n : 1));
}

static void three_reanchor(const gesture_frame_t* frame) {
    three_mid(frame, &_three_mid_x, &_three_mid_y);
    _three_prev_x = _three_mid_x;
    _three_prev_y = _three_mid_y;
    unsigned n = frame->count < 3 ? frame->count : 3;
    for (unsigned i = 0; i < 3; i++)
        _three_ids[i] = i < n ? frame->contacts[i].id : 0xff;
}

static void three_anchor(const gesture_frame_t* frame) {
    three_reanchor(frame);
    _three_start_x = _three_mid_x;
    _three_start_y = _three_mid_y;
    _three_scroll_acc = 0;
    _three_scroll_acc_x = 0;
    _three_scrolled = false;
}

static bool three_track(const gesture_frame_t* frame) {
    const gesture_contact_t* found[3] = { NULL, NULL, NULL };
    for (unsigned i = 0; i < frame->count; i++) {
        for (unsigned j = 0; j < 3; j++) {
            if (found[j] == NULL && frame->contacts[i].id == _three_ids[j])
                found[j] = &frame->contacts[i];
        }
    }
    if (found[0] == NULL || found[1] == NULL || found[2] == NULL) {
        three_reanchor(frame);
        return false;
    }
    uint32_t sx = (uint32_t)found[0]->x + found[1]->x + found[2]->x;
    uint32_t sy = (uint32_t)found[0]->y + found[1]->y + found[2]->y;
    _three_mid_x = (uint16_t)(sx / 3U);
    _three_mid_y = (uint16_t)(sy / 3U);
    return true;
}

static void three_drain(gesture_emit_fn emit) {
    while (_three_scroll_acc <= -(int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_UP, _three_mid_x, _three_mid_y);
        _three_scroll_acc += (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _three_scrolled = true;
    }
    while (_three_scroll_acc >= (int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_DOWN, _three_mid_x, _three_mid_y);
        _three_scroll_acc -= (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _three_scrolled = true;
    }
    while (_three_scroll_acc_x <= -(int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_LEFT, _three_mid_x, _three_mid_y);
        _three_scroll_acc_x += (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _three_scrolled = true;
    }
    while (_three_scroll_acc_x >= (int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_RIGHT, _three_mid_x, _three_mid_y);
        _three_scroll_acc_x -= (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _three_scrolled = true;
    }
}

void gesture_reset(void) {
    _state = GS_IDLE;
}

/* Same gesture, different contact pair (a finger switched): keep the
 * scroll/click state so a lift after a finger walk cannot re-arm a
 * phantom right click. */
static void two_reanchor(const gesture_contact_t* a, const gesture_contact_t* b) {
    _two_ids[0] = a->id;
    _two_ids[1] = b->id;
    _two_mid_x = (uint16_t)(((uint32_t)a->x + b->x) / 2U);
    _two_mid_y = (uint16_t)(((uint32_t)a->y + b->y) / 2U);
    _two_prev_x = _two_mid_x;
    _two_prev_y = _two_mid_y;
    _two_dist_prev = two_dist(a, b);
}

/* Fresh two-finger gesture: full reset of the scroll/click/pinch state. */
static void two_anchor(const gesture_contact_t* a, const gesture_contact_t* b) {
    two_reanchor(a, b);
    _two_start_x = _two_mid_x;
    _two_start_y = _two_mid_y;
    _scroll_acc = 0;
    _scroll_acc_x = 0;
    _two_scrolled = false;
    _two_pinch_acc = 0;
    _two_pinched = false;
}

/* Keep tracking the original contact pair when both are still present so a
 * frame-order shuffle cannot jump the midpoint; otherwise re-anchor on the
 * frame's first two contacts and suppress this frame's delta.  Returns
 * false when re-anchored. */
static bool two_pair(const gesture_frame_t* frame,
        const gesture_contact_t** a, const gesture_contact_t** b) {
    const gesture_contact_t* found_a = NULL;
    const gesture_contact_t* found_b = NULL;

    for (unsigned i = 0; i < frame->count; i++) {
        if (found_a == NULL && frame->contacts[i].id == _two_ids[0])
            found_a = &frame->contacts[i];
        else if (found_b == NULL && frame->contacts[i].id == _two_ids[1])
            found_b = &frame->contacts[i];
    }
    if (found_a != NULL && found_b != NULL) {
        *a = found_a;
        *b = found_b;
        return true;
    }
    two_reanchor(&frame->contacts[0], &frame->contacts[1]);
    return false;
}

/* Drain the accumulated midpoint travel into direction-only notches: wheel
 * events carry no magnitude, so a swipe is quantized at a fixed pixel
 * step.  Fingers moving down scroll the content down. */
static void two_drain(gesture_emit_fn emit) {
    while (_scroll_acc <= -(int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_UP, _two_mid_x, _two_mid_y);
        _scroll_acc += (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _two_scrolled = true;
    }
    while (_scroll_acc >= (int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_DOWN, _two_mid_x, _two_mid_y);
        _scroll_acc -= (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _two_scrolled = true;
    }
    while (_scroll_acc_x <= -(int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_LEFT, _two_mid_x, _two_mid_y);
        _scroll_acc_x += (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _two_scrolled = true;
    }
    while (_scroll_acc_x >= (int32_t)GESTURE_SCROLL_NOTCH_PX) {
        emit(GESTURE_EVT_SCROLL_RIGHT, _two_mid_x, _two_mid_y);
        _scroll_acc_x -= (int32_t)GESTURE_SCROLL_NOTCH_PX;
        _two_scrolled = true;
    }
}

void gesture_process(const gesture_frame_t* frame, uint64_t now_ms,
        gesture_emit_fn emit) {
    unsigned n = frame->count;
    if (n > GESTURE_MAX_TOUCH)
        n = GESTURE_MAX_TOUCH;

    switch (_state) {
    case GS_IDLE:
        if (n == 1) {
            _state = GS_PENDING;
            _down_x = _px = frame->contacts[0].x;
            _down_y = _py = frame->contacts[0].y;
            _pending_ms = now_ms;
        } else if (n == 2) {
            two_anchor(&frame->contacts[0], &frame->contacts[1]);
            _state = GS_TWO;
        } else if (n == 3) {
            three_anchor(frame);
            _state = GS_THREE;
        } else if (n >= 4) {
            four_anchor(frame);
            _state = GS_FOUR;
        }
        break;

    case GS_PENDING:
        if (n >= 4) {
            four_anchor(frame);
            _state = GS_FOUR;
        } else if (n == 3) {
            three_anchor(frame);
            _state = GS_THREE;
        } else if (n == 2) {
            two_anchor(&frame->contacts[0], &frame->contacts[1]);
            _state = GS_TWO;
        } else if (n == 1) {
            int32_t dx, dy;
            _px = frame->contacts[0].x;
            _py = frame->contacts[0].y;
            dx = (int32_t)_px - _down_x;
            dy = (int32_t)_py - _down_y;
            if (dx * dx + dy * dy >
                    (int32_t)GESTURE_TAP_MOVE_PX *
                    (int32_t)GESTURE_TAP_MOVE_PX) {
                emit(GESTURE_EVT_LEFT_DOWN, _px, _py);
                _state = GS_LEFT;
            }
        } else {
            /* Released while still deciding: a tap is a click. */
            emit(GESTURE_EVT_LEFT_DOWN, _down_x, _down_y);
            emit(GESTURE_EVT_LEFT_UP, _px, _py);
            _state = GS_IDLE;
        }
        break;

    case GS_LEFT:
        if (n >= 4) {
            emit(GESTURE_EVT_LEFT_UP, _px, _py);
            four_anchor(frame);
            _state = GS_FOUR;
        } else if (n == 3) {
            emit(GESTURE_EVT_LEFT_UP, _px, _py);
            three_anchor(frame);
            _state = GS_THREE;
        } else if (n >= 2) {
            emit(GESTURE_EVT_LEFT_UP, _px, _py);
            two_anchor(&frame->contacts[0], &frame->contacts[1]);
            _state = GS_TWO;
        } else if (n == 1) {
            _px = frame->contacts[0].x;
            _py = frame->contacts[0].y;
            emit(GESTURE_EVT_LEFT_DOWN, _px, _py);
        } else {
            emit(GESTURE_EVT_LEFT_UP, _px, _py);
            _state = GS_IDLE;
        }
        break;

    case GS_TWO:
        if (n >= 4) {
            four_anchor(frame);
            _state = GS_FOUR;
        } else if (n == 3) {
            three_anchor(frame);
            _state = GS_THREE;
        } else if (n >= 2) {
            const gesture_contact_t *a, *b;
            if (two_pair(frame, &a, &b)) {
                _two_mid_x = (uint16_t)(((uint32_t)a->x + b->x) / 2U);
                _two_mid_y = (uint16_t)(((uint32_t)a->y + b->y) / 2U);
                int32_t mdx = (int32_t)_two_mid_x - _two_prev_x;
                int32_t mdy = (int32_t)_two_mid_y - _two_prev_y;
                uint32_t dist = two_dist(a, b);
                int32_t dd = (int32_t)dist - (int32_t)_two_dist_prev;
                _two_prev_x = _two_mid_x;
                _two_prev_y = _two_mid_y;
                _two_dist_prev = dist;

                int32_t abs_dd = dd < 0 ? -dd : dd;
                int32_t abs_mid = (mdx < 0 ? -mdx : mdx) + (mdy < 0 ? -mdy : mdy);
                if (!_two_scrolled && (_two_pinched || abs_dd > abs_mid)) {
                    _two_pinch_acc += dd;
                    while (_two_pinch_acc >= (int32_t)GESTURE_PINCH_NOTCH_PX) {
                        emit(GESTURE_EVT_PINCH_OUT, _two_mid_x, _two_mid_y);
                        _two_pinch_acc -= (int32_t)GESTURE_PINCH_NOTCH_PX;
                        _two_pinched = true;
                        _scroll_acc = 0;
                        _scroll_acc_x = 0;
                    }
                    while (_two_pinch_acc <= -(int32_t)GESTURE_PINCH_NOTCH_PX) {
                        emit(GESTURE_EVT_PINCH_IN, _two_mid_x, _two_mid_y);
                        _two_pinch_acc += (int32_t)GESTURE_PINCH_NOTCH_PX;
                        _two_pinched = true;
                        _scroll_acc = 0;
                        _scroll_acc_x = 0;
                    }
                }
                if (!_two_pinched) {
                    _scroll_acc += mdy;
                    _scroll_acc_x += mdx;
                    two_drain(emit);
                }
            }
        } else {
            int32_t dx = (int32_t)_two_mid_x - _two_start_x;
            int32_t dy = (int32_t)_two_mid_y - _two_start_y;
            /* A still press released without scrolling/pinching is a right click. */
            if (!_two_scrolled && !_two_pinched &&
                    dx * dx + dy * dy <=
                    (int32_t)GESTURE_TAP_MOVE_PX *
                    (int32_t)GESTURE_TAP_MOVE_PX) {
                emit(GESTURE_EVT_RIGHT_DOWN, _two_mid_x, _two_mid_y);
                emit(GESTURE_EVT_RIGHT_UP, _two_mid_x, _two_mid_y);
            }
            _state = (n == 0) ? GS_IDLE : GS_REST;
        }
        break;

    case GS_REST:
        if (n == 0) {
            _state = GS_IDLE;
        } else if (n >= 4) {
            four_anchor(frame);
            _state = GS_FOUR;
        } else if (n == 3) {
            three_anchor(frame);
            _state = GS_THREE;
        } else if (n >= 2) {
            two_anchor(&frame->contacts[0], &frame->contacts[1]);
            _state = GS_TWO;
        }
        break;

    case GS_THREE:
        if (n >= 4) {
            four_anchor(frame);
            _state = GS_FOUR;
        } else if (n == 3) {
            if (three_track(frame)) {
                _three_scroll_acc += (int32_t)_three_mid_y - _three_prev_y;
                _three_scroll_acc_x += (int32_t)_three_mid_x - _three_prev_x;
                _three_prev_x = _three_mid_x;
                _three_prev_y = _three_mid_y;
                three_drain(emit);
            }
        } else {
            int32_t dx = (int32_t)_three_mid_x - _three_start_x;
            int32_t dy = (int32_t)_three_mid_y - _three_start_y;
            if (!_three_scrolled &&
                    dx * dx + dy * dy <=
                    (int32_t)GESTURE_TAP_MOVE_PX *
                    (int32_t)GESTURE_TAP_MOVE_PX) {
                emit(GESTURE_EVT_MIDDLE_DOWN, _three_mid_x, _three_mid_y);
                emit(GESTURE_EVT_MIDDLE_UP, _three_mid_x, _three_mid_y);
            }
            _state = (n == 0) ? GS_IDLE : GS_THREE_REST;
        }
        break;

    case GS_THREE_REST:
        if (n == 0) {
            _state = GS_IDLE;
        } else if (n >= 4) {
            four_anchor(frame);
            _state = GS_FOUR;
        } else if (n == 3) {
            three_anchor(frame);
            _state = GS_THREE;
        }
        break;

    case GS_FOUR:
        if (n >= 4) {
            if (four_track(frame) && !_four_swiped) {
                int32_t dx = (int32_t)_four_mid_x - _four_start_x;
                int32_t dy = (int32_t)_four_mid_y - _four_start_y;
                int32_t ax = dx < 0 ? -dx : dx;
                int32_t ay = dy < 0 ? -dy : dy;
                if (ax >= (int32_t)GESTURE_FOUR_SWIPE_PX ||
                        ay >= (int32_t)GESTURE_FOUR_SWIPE_PX) {
                    if (ax >= ay)
                        emit(dx < 0 ? GESTURE_EVT_FOUR_SWIPE_LEFT
                                    : GESTURE_EVT_FOUR_SWIPE_RIGHT,
                                _four_mid_x, _four_mid_y);
                    else
                        emit(dy < 0 ? GESTURE_EVT_FOUR_SWIPE_UP
                                    : GESTURE_EVT_FOUR_SWIPE_DOWN,
                                _four_mid_x, _four_mid_y);
                    _four_swiped = true;
                }
            }
        } else {
            int32_t dx = (int32_t)_four_mid_x - _four_start_x;
            int32_t dy = (int32_t)_four_mid_y - _four_start_y;
            if (!_four_swiped &&
                    dx * dx + dy * dy <=
                    (int32_t)GESTURE_TAP_MOVE_PX *
                    (int32_t)GESTURE_TAP_MOVE_PX) {
                emit(GESTURE_EVT_FOUR_TAP, _four_mid_x, _four_mid_y);
            }
            _state = (n == 0) ? GS_IDLE : GS_FOUR_REST;
        }
        break;

    case GS_FOUR_REST:
        if (n == 0) {
            _state = GS_IDLE;
        } else if (n >= 4) {
            four_anchor(frame);
            _state = GS_FOUR;
        }
        break;
    }
}

void gesture_tick(uint64_t now_ms, gesture_emit_fn emit) {
    if (_state == GS_PENDING &&
            now_ms - _pending_ms >= GESTURE_PENDING_MS) {
        emit(GESTURE_EVT_LEFT_DOWN, _px, _py);
        _state = GS_LEFT;
    }
}