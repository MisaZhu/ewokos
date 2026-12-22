#ifndef MACOSXWM_H
#define MACOSXWM_H

#include <stdio.h>
#include <x++/XWM.h>
#include <font/font.h>

using namespace Ewok;

/*MacosxWM replicates the Apple Mac OS X "Aqua" window decoration: a light
  pinstriped title bar with a soft vertical gradient, three gel "traffic
  light" buttons at the top-left (red close, amber minimize, green zoom),
  rounded top corners over square bottom corners, a thin gray border ring
  with a gradient bottom band, a diagonal-ridge grow box at the bottom-right
  and a soft drop shadow. The desktop is the flowing Aqua blue wallpaper,
  generated procedurally so no binary asset is required. Unfocused windows
  keep the layout but fade the stripes, gray out the gel buttons and dim the
  title text. Frame width, title height, corner radius and shadow follow the
  theme so setup's sliders can retune them.*/
class MacosxWM : public XWM {
protected:
	void getColor(uint32_t *fg, uint32_t* bg, bool top);
	void getClose(xinfo_t* info, grect_t* r);
	void getMin(xinfo_t* info, grect_t* r);
	void getMax(xinfo_t* info, grect_t* r);
	void getResize(xinfo_t* info, grect_t* r);
	void updateTheme(bool loadFromX);
	graph_t* genDesktopPattern(void);
	void drawDesktop(graph_t* g);

	void drawDragFrame(graph_t* g, grect_t* r);
	void drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top);
	void drawTitle(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top);
	void drawShadow(graph_t* desktop_g, graph_t* g, xinfo_t* info, bool top);
	void cutTopCorners(graph_t* frame_g, grect_t* fr, bool top, bool hasTitle);
public:
	MacosxWM(void);
	~MacosxWM(void);
private:
	graph_t* cornerMask[2]; /*top-left / top-right quarter-disk alpha masks*/
	graph_t* cornerRing[2]; /*outer 1px outline annulus coverage, same corners*/
	graph_t* cornerInner[2]; /*inner concentric disk: content boundary*/
	graph_t* cornerLine[2]; /*inner definition line annulus at the band edge*/
	int cornerMaskSize;
	int cornerMaskFw;
	graph_t* aquaSrc; /*small procedural wallpaper source, fit-scaled per screen*/
};

#endif