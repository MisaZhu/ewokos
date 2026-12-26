#include <Widget/EditLine.h>
#include <x++/XTheme.h>
#include <ewoksys/keydef.h>

using namespace std;
namespace Ewok {

void EditLine::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle()) {
		paintStyle(g, theme, r, false);
		font_t* font = theme->getFont();
		const Style* sp = computedStyle();
		if(font == NULL || sp == NULL)
			return;
		const Style& s = *sp;
		uint32_t fg = s.hasColor ? s.color :
			(disabled ? theme->basic.fgDisableColor : theme->basic.fgColor);
		int opacity = s.opacity < 0 ? 100 : s.opacity;
		if(opacity < 100)
			fg = (fg & 0xffffffu) | ((((fg >> 24) * opacity + 50) / 100) << 24);
		int edge = s.borderWidth > 0 ? s.borderWidth : 0;
		int padL = (s.paddingLeft > 0 ? s.paddingLeft : 0) + edge;
		int padR = (s.paddingRight > 0 ? s.paddingRight : 0) + edge;
		int padT = (s.paddingTop > 0 ? s.paddingTop : 0) + edge;
		int padB = (s.paddingBottom > 0 ? s.paddingBottom : 0) + edge;
		int tx = r.x + padL;
		int ty = r.y + padT;
		int tw = r.w - padL - padR;
		int th = r.h - padT - padB;
		int size = s.fontSize > 0 ? s.fontSize : (int)theme->basic.fontSize;
		string shown = masked ? string(content.length(), '*') : content;
		if(tw > 0 && th > 0) {
			if(shown.empty() && !placeholder.empty() && !focused()) {
				uint32_t ph = (fg & 0xffffffu) | 0x80000000u;
				graph_draw_text_font_align(g, tx, ty, tw, th, placeholder.c_str(), font, size,
						ph, FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER);
			}
			else
				graph_draw_text_font_align(g, tx, ty, tw, th, shown.c_str(), font, size,
						fg, FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER);
		}
		if(focused() && showCur && !readonlyFlag) {
			int cw = 0;
			font_text_size(shown.c_str(), font, size, (uint32_t*)&cw, NULL);
			graph_fill_rect(g, tx + cw + 2, ty + (th - size) / 2, 4, size, fg);
		}
		return;
	}
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	
	uint32_t bgColor = theme->basic.bgColor;
	uint32_t fgColor = theme->basic.fgColor;
	if(!focused()) {
		bgColor = theme->basic.bgDisableColor;
		fgColor = theme->basic.fgDisableColor;
	}

	graph_fill_3d(g, r.x, r.y, r.w, r.h, bgColor, true);
	string shown = masked ? string(content.length(), '*') : content;
	if(shown.empty() && !placeholder.empty() && !focused())
		graph_draw_text_font_align(g, r.x+marginH, r.y + (r.h-theme->basic.fontSize)/2,
				r.w-marginH*2, r.h, placeholder.c_str(), font, theme->basic.fontSize,
				theme->basic.fgDisableColor, FONT_ALIGN_NONE);
	else
		graph_draw_text_font_align(g, r.x+marginH, r.y + (r.h-theme->basic.fontSize)/2,
				r.w-marginH*2, r.h, shown.c_str(), font, theme->basic.fontSize, fgColor, FONT_ALIGN_NONE);

	if(focused() && showCur && !readonlyFlag) {
		int32_t cw;
		font_text_size(shown.c_str(), font, theme->basic.fontSize, (uint32_t*)&cw, NULL);
		graph_fill_rect(g, r.x+marginH + cw + 2, r.y + (r.h-theme->basic.fontSize)/2, 4, theme->basic.fontSize, fgColor); 
	}
}

void EditLine::setContent(const string& content) {
	this->content = content;
	update();
}

bool EditLine::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;

	uint32_t v = ev->value.im.value;
	bool changed = false;
	if(v == KEY_ENTER) {
		submit();
		onInput(v);
		return true;
	}
	if(!readonlyFlag) {
		if(v == KEY_BACKSPACE || v == CONSOLE_LEFT) {
			if(content.length() > 0) {
				content = content.substr(0, content.length()-1);
				changed = true;
			}
		}
		else if(v > 27 && v != KEY_LSHIFT && v != KEY_RSHIFT && v != KEY_CTRL) {
			if(maxLength <= 0 || (int)content.length() < maxLength) {
				content += (char)v;
				changed = true;
			}
		}
	}
	if(changed && onChange)
		onChange(content);
	onInput(v);
	update();
	return true;
}

void EditLine::onTimer(uint32_t timerFPS, uint32_t timerSteps) {
	if(curTimerCounter*2 >= timerFPS) {
		curTimerCounter = 0;
		showCur = !showCur;
		update();
	}
	else
		curTimerCounter++;
}

void EditLine::setOnInputFunc(InputFuncT func, void* arg) {
	onInputFunc = func;
	onInputFuncArg = arg;
}

void EditLine::onInput(uint32_t key) {
	if(onInputFunc != NULL)
		onInputFunc(this, key, onInputFuncArg);
}

EditLine::EditLine() {
	showCur = true;
	showXIM = false;
	curTimerCounter = 0;
	onInputFunc = NULL;
	onInputFuncArg = NULL;
	readonlyFlag = false;
	masked = false;
	maxLength = 0;
}

void EditLine::setPlaceholder(const string& text) {
	placeholder = text;
	update();
}

bool EditLine::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(getRoot() != NULL)
			getRoot()->focus(this);
		showXIM = !showXIM;
		if(getWin() != NULL)
			getWin()->callXIM(showXIM);
		return true;
	}
	return Widget::onMouse(ev);
}

}