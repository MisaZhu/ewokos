#ifndef MAC9WM_H
#define MAC9WM_H

#include <stdio.h>
#include <x++/XWM.h>
#include <font/font.h>

using namespace Ewok;

/*Mac9WM replicates the Apple Mac OS 9 "Platinum" window decoration:
  a thin raised platinum-gray frame with a black outer outline and a
  white/gray bevel, square corners, and a title bar carrying fine
  horizontal pinstripes when focused (plain light gray when not). The
  title is centered in black on a solid plate that interrupts the stripes.
  A beveled close box sits at the top-left; a collapse (window-shade) box
  and a zoom box sit at the top-right. The bottom-right corner carries the
  classic diagonal-ridge grow box. No rounded corners, no unfocused
  translucency and no drop shadow by default (the stock XWM shadow bands
  appear when theme.shadow > 0). Frame width and shadow follow the theme so
  setup's sliders can retune them.*/
class Mac9WM : public XWM {
protected:
	void getColor(uint32_t *fg, uint32_t* bg, bool top);
	void getClose(xinfo_t* info, grect_t* r);
	void getMin(xinfo_t* info, grect_t* r);
	void getMax(xinfo_t* info, grect_t* r);
	void getResize(xinfo_t* info, grect_t* r);
	void updateTheme(bool loadFromX);
	graph_t* genDesktopPattern(void);

	void drawDragFrame(graph_t* g, grect_t* r);
	void drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top);
	void drawTitle(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top);
public:
	Mac9WM(void);
	~Mac9WM(void);
};

#endif