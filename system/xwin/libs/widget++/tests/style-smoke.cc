// Headless smoke test. Uses the same event, layout and paint paths as WidgetWin.
#include <Widget/RootWidget.h>
#include <Widget/LabelButton.h>
#include <Widget/Label.h>
#include <stdio.h>

using namespace Ewok;
static uint32_t pixels[180*96];
class Surface : public RootWidget {
public:
	void draw(graph_t* g, XTheme* theme) {
		repaint(g,theme);
		clearDamage();
	}
	void tick() { doTimer(20,1); }
};

#define CHECK(test) do { if(!(test)) {printf("WIDGET_STYLE_FAIL line=%d\n", __LINE__); return 1;} } while(0)

int main() {
	graph_t graph;
	graph_init(&graph,pixels,180,96);
	XTheme theme;
	theme.basic.bgColor = 0xff112233;
	Surface root;
	root.resizeTo(180,96);
	root.setPartialRepaint(true);
	root.setClass("flex-row p-2 gap-1 bg-white");
	LabelButton* button = new LabelButton("Select");
	button->setClass("w-16 bg-black hover:bg-white active:bg-red-500 disabled:bg-black focus:bg-blue-500 rounded-lg");
	root.add(button);
	Label* label = new Label("Name");
	label->setClass("bg-white dark:bg-black");
	root.add(label);
	root.draw(&graph,&theme);
	grect_t a=button->getRootArea(), b=label->getRootArea();
	CHECK(a.x==8 && a.y==8 && a.w==64 && a.h==80);
	CHECK(b.x==76 && b.w==96 && b.h==80);
	const int sample=30*180+28;
	CHECK(pixels[sample]==0xff000000 && pixels[8*180+8]==0xffffffff);
	xevent_t ev={};
	ev.type=XEVT_MOUSE;
	ev.value.mouse.x=28;
	ev.value.mouse.y=30;
	ev.state=MOUSE_STATE_MOVE;
	root.sendEvent(&ev);
	CHECK(!root.isDmgFull() && root.hasDamage());
	root.draw(&graph,&theme);
	CHECK(pixels[sample]==0xffffffff);
	ev.state=MOUSE_STATE_DOWN;
	root.sendEvent(&ev);
	root.draw(&graph,&theme);
	CHECK(pixels[sample]==Style::resolve("bg-red-500").background);
	ev.state=MOUSE_STATE_UP;
	root.sendEvent(&ev);
	button->disable();
	root.draw(&graph,&theme);
	CHECK(pixels[sample]==0xff000000);
	button->enable();
	root.focus(button);
	root.draw(&graph,&theme);
	CHECK(pixels[sample]==Style::resolve("bg-blue-500").background);
	root.setStyleTheme(true);
	root.draw(&graph,&theme);
	CHECK(pixels[30*180+100]==0xff000000);
	label->setClass("bg-white transition-colors duration-100");
	root.draw(&graph,&theme);
	root.tick();
	root.draw(&graph,&theme);
	CHECK(pixels[30*180+100]!=0xff000000 && pixels[30*180+100]!=0xffffffff);
	root.tick();
	root.draw(&graph,&theme);
	CHECK(pixels[30*180+100]==0xffffffff);
	root.setClass(NULL);
	button->setClass(NULL);
	label->setClass(NULL);
	CHECK(button->getRootArea().w==90 && !label->computedStyle());
	puts("WIDGET_STYLE_OK");
	return 0;
}
