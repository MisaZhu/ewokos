#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Blank.h>
#include <x++/X.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <time.h>
#include "QuickPanel.h"

using namespace Ewok;

class PowerInfo : public Widget {
	int powerFD;
	int present;
	int ac;
	int batt;
	int charging;
	QuickPanel* panel;

	/*lightning bolt, drawn as two overlapping triangles since libgraph
	  has no filled polygon, zigzag reads well even at small sizes*/
	void drawBolt(graph_t* g, int x, int y, int w, int h, uint32_t color) {
		graph_fill_triangle(g,
				x + w*6/10, y,
				x + w/10,   y + h*55/100,
				x + w*55/100, y + h*55/100, color);
		graph_fill_triangle(g,
				x + w*45/100, y + h*45/100,
				x + w*9/10,   y + h*45/100,
				x + w*35/100, y + h, color);
	}

	void drawCharging(graph_t* g, XTheme* theme, const grect_t& r, int bat) {
		static int b = 0;
		int w = r.w*bat*b/300;
		graph_gradation(g, r.x+r.w-w, r.y, w, r.h, 0xffffffff, 0xff22dd22, true);

		int boltW = r.h;
		drawBolt(g, r.x + r.w - boltW, r.y, boltW, r.h, 0xff000000);

		char txt[8];
		snprintf(txt, 7, "%d%%", bat);
		graph_draw_text_font_align(g, r.x, r.y, r.w-boltW, r.h,
					txt, theme->getFont(), theme->basic.fontSize, 0xff000000, FONT_ALIGN_CENTER);
		b++;
		b%=4;
	}

	void drawBat(graph_t* g, XTheme* theme, const grect_t& r, int bat) {
		int w = r.w*bat/100;
		graph_gradation(g, r.x+r.w-w, r.y, w, r.h, 0xffffffff, 0xff22dd22, true);

		char txt[8];
		snprintf(txt, 7, "%d%%", bat);
		graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
					txt, theme->getFont(), theme->basic.fontSize, 0xff000000, FONT_ALIGN_CENTER);
	}

	void drawPowerState(graph_t* g, XTheme* theme, const grect_t& r) {
		const char* txt = "AC";
		if(present < 0)
			txt = "--";
		else if(!ac)
			txt = "--";
		graph_draw_text_font_align(g, r.x+1, r.y+1, r.w, r.h,
					txt, theme->getFont(), theme->basic.fontSize, 0xff000000, FONT_ALIGN_CENTER);
		graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
					txt, theme->getFont(), theme->basic.fontSize,
					ac ? 0xff22dd22 : 0xffcccccc, FONT_ALIGN_CENTER);
	}

	void drawBase(graph_t* g, grect_t& r) {
		graph_gradation(g, r.x, r.y+2, 5, r.h-4, 0xffffffff, 0xffaaaaaa, true);
		graph_rect(g, r.x, r.y+2, 5, r.h-4, 0xff000000);
		r.x += 2;
		r.w -= 2;

		graph_gradation(g, r.x, r.y, r.w, r.h, 0xffffffff, 0xff888888, true);
		graph_rect(g, r.x, r.y, r.w, r.h, 0xff000000);
		r.x++;
		r.y++;
		r.w -= 2;
		r.h -= 2;
	}

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		//graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
		if(present <= 0) {
			drawPowerState(g, theme, r);
			return;
		}
		grect_t rb = {r.x+4, r.y+4, r.w-8, r.h-8};
		drawBase(g, rb);
		if(charging)
			drawCharging(g, theme, rb, batt);
		else
			drawBat(g, theme, rb, batt);
	}

	bool onMouse(xevent_t* ev) {
		if(ev->state != MOUSE_STATE_CLICK || panel == NULL)
			return false;
		panel->toggle(this);
		return true;
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		bool changed = false;
		if((timerSteps % 4) == 0) {
			if(powerFD < 0)
				powerFD = ::open("/dev/power0", O_RDONLY);

			if(powerFD < 0)
				return;

			uint8_t buf[4];
			if(read(powerFD, buf, 3) != 3)
				return;
			int np = buf[0] ? 1 : 0;
			int na = buf[1] ? 1 : 0;
			int nb = np ? buf[2] : 0;
			changed = (present != np) || (ac != na) ||
				(present > 0 && ((charging != na) || (batt != nb)));
			present = np;
			ac = na;
			if(present) {
				charging = na;
				batt = nb;
			} else {
				charging = 0;
				batt = 0;
			}
		}
		/* only the charging bolt animates per tick: an unchanged level must
		 * not repaint, every repaint here recomposites the glass above */
		if(changed || charging)
			update();
	}

public:
	inline PowerInfo() {
		powerFD = -1;
		present = -1;
		ac = 0;
		batt = 0;
		charging = 0;
		panel = NULL;
		setAlpha(true);
	}

	inline void setPanel(QuickPanel* p) { panel = p; }
	
	inline ~PowerInfo() {
		if(powerFD > 0)
			::close(powerFD);
	}
};


class TempInfo : public Widget {
	int tempC;
	bool valid;

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		char txt[16];
		if(valid)
			snprintf(txt, sizeof(txt), "%dC", tempC);
		else
			snprintf(txt, sizeof(txt), "--C");
		graph_draw_text_font_align(g, r.x+1, r.y+1, r.w, r.h,
					txt, theme->getFont(), theme->basic.fontSize, 0xff000000, FONT_ALIGN_CENTER);
		graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
					txt, theme->getFont(), theme->basic.fontSize, 0xffcccccc, FONT_ALIGN_CENTER);
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		if((timerSteps % 4) != 0)
			return;
		char buf[128];
		int n = -1;
		int fd = ::open("/dev/temp0", O_RDONLY);
		if(fd >= 0) {
			n = (int)read(fd, buf, sizeof(buf) - 1);
			::close(fd);
		}
		int mc = -1;
		if(n > 0) {
			buf[n] = 0;
			char* p = strstr(buf, "tctl_mc=");
			if(p != NULL)
				sscanf(p + 8, "%d", &mc);
		}
		int nv = (mc >= 0);
		int nc = nv ? (mc + 500) / 1000 : 0;
		if(valid != nv || tempC != nc) {
			valid = nv;
			tempC = nc;
			update();
		}
	}

public:
	inline TempInfo() {
		tempC = 0;
		valid = false;
		setAlpha(true);
	}
};

class DateTime : public Widget {
	uint32_t sec;
    uint32_t min;
    uint32_t hour;

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		char txt[16];
		snprintf(txt, 15, "%02d:%02d:%02d", hour, min, sec);
		graph_draw_text_font_align(g, r.x+1, r.y+1, r.w, r.h,
					txt, theme->getFont(), theme->basic.fontSize, 0xff000000, FONT_ALIGN_CENTER);
		graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
					txt, theme->getFont(), theme->basic.fontSize, 0xffcccccc, FONT_ALIGN_CENTER);
	}

    uint32_t updateTime() {
		time_t now = time(NULL);
		struct tm time_info;
        localtime_r(&now, &time_info);
		return time_info.tm_hour * 3600 + time_info.tm_min * 60 + time_info.tm_sec;
    }

    void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
        uint32_t ksec = updateTime();
		if(ksec == 0)
			return;

        uint32_t m = ksec / 60;
        uint32_t h = m / 60;
        m = m % 60;
        uint32_t s = ksec % 60;
        if(h == hour && m == min && s == sec)
            return;
        hour = h;
        min = m;
        sec = s;
        update();
    }
public:
	inline DateTime() {
        sec = 0;
        min = 0;
        hour = 0;
		setAlpha(true);
    }
};

class RWidget: public RootWidget {
	QuickPanel* panel;
	Widget* powerInfo;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_set(g, r.x, r.y, r.w, r.h, 0x44000000);

		const char* logo = "EwokOS micro-kernel";
		graph_draw_text_font(g, r.x+4+1, r.y+1, logo,
					theme->getFont(), theme->basic.fontSize, 0xff000000);
		graph_draw_text_font(g, r.x+4, r.y, logo,
					theme->getFont(), theme->basic.fontSize, 0xffcccccc);
	}

	/*the bar is a NO_FOCUS window, so pressing it never unfocuses the
	  panel; a press anywhere on the bar outside the battery still counts
	  as "outside" and must close the panel (battery presses toggle it)*/
	bool onEvent(xevent_t* ev) {
		if(ev->type == XEVT_MOUSE && ev->state == MOUSE_STATE_DOWN &&
				panel != NULL && powerInfo != NULL && panel->shown()) {
			grect_t r = powerInfo->getScreenArea();
			if(!check_in_rect(ev->value.mouse.x, ev->value.mouse.y, &r))
				panel->hide();
		}
		return Container::onEvent(ev);
	}
public:
	RWidget(): panel(NULL), powerInfo(NULL) { }
	void setPanel(QuickPanel* p, Widget* pi) { panel = p; powerInfo = pi; }
};

int main(int argc, char** argv) {
	X x;
	xscreen_info_t scr;
	X::getScreenInfo(scr, 0);

	WidgetWin win;
	RWidget* root = new RWidget();
	win.setRoot(root);
	win.setAlpha(true);
	root->setType(Container::HORIZONTAL);

	Blank* blank = new Blank();
	blank->setAlpha(true);
	root->add(blank);

	DateTime* datetime = new DateTime();
	datetime->fix(X::hidpiSize(96), 0);
	root->add(datetime);

	/*the temperature readout rides /dev/temp0 (the strix.halo tempd
	  tctl_mc= protocol); on machines without that sensor the widget
	  would paint a permanent "--C" placeholder, so it only exists
	  when the device is present at boot (tempd starts before xsession)*/
	int tempFD = ::open("/dev/temp0", O_RDONLY);
	if(tempFD >= 0) {
		::close(tempFD);
		TempInfo* tempInfo = new TempInfo();
		tempInfo->fix(X::hidpiSize(40), 0);
		root->add(tempInfo);
	}

	QuickPanel* panel = new QuickPanel();

	PowerInfo* powerInfo = new PowerInfo();
	powerInfo->fix(X::hidpiSize(48), 0);
	powerInfo->setPanel(panel);
	root->add(powerInfo);
	root->setPanel(panel, powerInfo);

	win.open(&x, -1, 0, 0, scr.size.w, X::hidpiSize(20), "statusbar", XWIN_STYLE_NO_FOCUS | XWIN_STYLE_SYSBOTTOM | XWIN_STYLE_NO_FRAME | XWIN_STYLE_NO_TITLE | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(2);
	widgetXRun(&x, &win);
	return 0;
}