/*
 * xeyes -- the classic X11 eyes as a native EwokOS sprite window.
 *
 * Same style as apps/clock: XWIN_STYLE_SPRITE (no frame, no title) with an
 * alpha workspace, so nothing is drawn but the two eyes themselves - the
 * desktop shows through everywhere else.  SpriteWin keeps the clock's
 * gestures: drag anywhere to move, the focus dot (top-left) closes.
 *
 * The pupils follow the pointer ANYWHERE on the screen, not just inside
 * this window: mouse events are only delivered to the window under the
 * pointer, so the position is polled from the xserver's global cursor
 * through X_DCNTL_GET_POINTER (the same query NX11's XQueryPointer uses)
 * and converted to widget-local coordinates with getInsidePos().
 */
#include <Widget/SpriteWin.h>
#include <Widget/WidgetX.h>
#include <x++/X.h>
#include <unistd.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/proto.h>
#include <openlibm.h>

using namespace Ewok;

class EyesWidget : public Widget {
    int32_t ptrX, ptrY;   /* pointer in widget-local coordinates */
    bool havePtr;

    /* scanline-filled ellipse: the graph library has circles only */
    static void fillEllipse(graph_t* g, int cx, int cy, int rx, int ry, uint32_t color) {
        if(rx < 1 || ry < 1)
            return;
        for(int dy = -ry; dy <= ry; dy++) {
            double t = (double)dy / ry;
            int hw = (int)(rx * sqrt(1.0 - t * t) + 0.5);
            graph_set(g, cx - hw, cy + dy, hw * 2 + 1, 1, color);
        }
    }

    /* one eye centred at (cx,cy), pupil looking toward (ptrX,ptrY) */
    void drawEye(graph_t* g, int cx, int cy, int rx, int ry) {
        int edge = X::hidpiSize(2);
        if(edge < 1)
            edge = 1;

        /* sclera: edge-coloured ellipse with a white one inside */
        fillEllipse(g, cx, cy, rx, ry, 0xff303038);
        fillEllipse(g, cx, cy, rx - edge, ry - edge, 0xffffffff);

        /* pupil offset, clamped to an ellipse that keeps it inside */
        int maxx = (int)(rx * 0.42);
        int maxy = (int)(ry * 0.42);
        double dx = 0, dy = 0;
        if(havePtr) {
            dx = (double)(ptrX - cx);
            dy = (double)(ptrY - cy);
            if(maxx > 0 && maxy > 0) {
                double t = sqrt((dx / maxx) * (dx / maxx) + (dy / maxy) * (dy / maxy));
                if(t > 1.0) {
                    dx /= t;
                    dy /= t;
                }
            }
        }
        int px = cx + (int)dx;
        int py = cy + (int)dy;

        int prx = (int)(rx * 0.34);
        int pry = (int)(ry * 0.42);
        if(prx < 2) prx = 2;
        if(pry < 2) pry = 2;
        fillEllipse(g, px, py, prx, pry, 0xff101014);

        /* a small glint so the eye looks alive */
        graph_fill_circle(g, px - prx / 2, py - pry / 2, prx > 3 ? prx / 2 : 2, 0xffffffff);
    }

protected:
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
        /* transparent background: only the eyes are opaque */
        graph_set(g, r.x, r.y, r.w, r.h, 0x0);

        int pad = X::hidpiSize(4);
        int ry = (r.h - pad * 2) / 2;
        int rx = ry * 3 / 4;
        int maxX = r.w / 4 - pad;
        if(rx > maxX)
            rx = maxX;
        if(ry < rx)
            ry = rx;
        if(rx < 4 || ry < 4)
            return;

        int cy = r.y + r.h / 2;
        drawEye(g, r.x + r.w / 4, cy, rx, ry);
        drawEye(g, r.x + r.w - r.w / 4, cy, rx, ry);
    }

    void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
        proto_t out;
        PF->init(&out);
        if(dev_cntl("/dev/x", X_DCNTL_GET_POINTER, NULL, &out) == 0 &&
                proto_read_int(&out) == 1) {
            int32_t px = proto_read_int(&out);
            int32_t py = proto_read_int(&out);
            gpos_t p = getInsidePos(px, py);
            if(!havePtr || p.x != ptrX || p.y != ptrY) {
                ptrX = p.x;
                ptrY = p.y;
                havePtr = true;
                update();
            }
        }
        PF->clear(&out);
    }

public:
    EyesWidget() {
        ptrX = ptrY = 0;
        havePtr = false;
    }
};

int main(int argc, char** argv) {
    X x;
    SpriteWin win;

    RootWidget* root = new RootWidget();
    win.setRoot(root);
    root->setType(Container::HORIZONTAL);

    EyesWidget* eyes = new EyesWidget();
    root->add(eyes);

    win.open(&x, -1, -1, -1, X::hidpiSize(100), X::hidpiSize(60), "X Eyes", XWIN_STYLE_SPRITE);
    win.setTimer(30);
    win.setAlpha(true);
    widgetXRun(&x, &win);
    return 0;
}