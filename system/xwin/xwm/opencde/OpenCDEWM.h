#ifndef OPENCDEWM_H
#define OPENCDEWM_H

#include <stdio.h>
#include <x++/XWM.h>
#include <font/font.h>

using namespace Ewok;

/*OpenCDEWM replicates the SGI IRIX 4Dwm / Motif window decoration:
  a flat raised "molding" frame with black outer/inner outlines and a
  two-pixel bevel on each edge, a flat title bar (khaki when focused,
  gray otherwise) carrying a left-aligned oblique title, a wide window
  menu button (engraved dash) on the left and a small minimize button
  plus a larger maximize button on the right. No rounded corners and no
  unfocused-window translucency; the drop shadow is theme-driven (off by
  default, the stock XWM shadow bands when theme.shadow > 0). Frame width
  and shadow follow the theme so setup's sliders can retune them.*/
class OpenCDEWM : public XWM {
protected:
	void getColor(uint32_t *fg, uint32_t* bg, bool top);
	void getMin(xinfo_t* info, grect_t* r);
	void getResize(xinfo_t* info, grect_t* r);
	void updateTheme(bool loadFromX);

	void drawDragFrame(graph_t* g, grect_t* r);
	void drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top);
	void drawTitle(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top);
public:
	OpenCDEWM(void);
	~OpenCDEWM(void);
};

#endif