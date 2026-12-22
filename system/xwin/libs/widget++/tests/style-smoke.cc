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
	root.setClass("grid grid-cols-2 gap-1 sm:grid-cols-4");
	label->setClass("bg-gradient-to-r from-black to-white");
	root.draw(&graph,&theme);
	b=label->getRootArea();
	CHECK(b.x==92 && b.w==88 && b.h==96);
	CHECK(pixels[30*180+92]==0xff000000 && pixels[30*180+179]==0xffffffff);
	CHECK(pixels[30*180+136]!=0xff000000 && pixels[30*180+136]!=0xffffffff);
	graph_unset_clip(&graph);
	styleGradient(&graph,{0,0,3,1},0,0xffff0000,0xff00ff00,Style::Right);
	CHECK(pixels[0]==0xffff0000 && pixels[2]==0xff00ff00);
	root.resizeTo(812,96);
	CHECK(label->getRootArea().w==200 && label->getRootArea().x==204);
	root.resizeTo(180,96);
	button->setName("save");
	button->setClass("item peer");
	label->setClass("last:bg-black peer-disabled:bg-blue-500");
	const StyleRule rules[]={
		{"RootWidget > LabelButton.item#save:first-child","bg-red-500"},
		{"#save + Label:last-child","text-blue-500"}
	};
	root.setStyleSheet({rules,2});
	CHECK(button->computedStyle()->background==Style::resolve("bg-red-500").background);
	CHECK(label->computedStyle()->color==Style::resolve("text-blue-500").color);
	button->disable();
	CHECK(label->computedStyle()->background==Style::resolve("bg-blue-500").background);
	root.setStyleSheet({});
	button->enable();
	root.setClass("flex-row bg-white");
	button->setClass("w-12 h-12 animate-spin bg-black");
	root.draw(&graph,&theme);
	CHECK(pixels[2*180+2]==0xff000000);
	root.tick();
	root.tick();
	root.draw(&graph,&theme);
	CHECK(pixels[2*180+2]==0xffffffff);
	label->setClass(NULL);
	button->setClass("w-12 h-12 bg-red-500 shadow-lg");
	root.draw(&graph,&theme);
	CHECK(pixels[24*180+49]!=0xffffffff);
	Style radial=Style::resolve("bg-radial from-white to-black");
	Style conic=Style::resolve("bg-conic from-red-500 via-green-500 to-red-500");
	graph_unset_clip(&graph);
	styleBox(&graph,{0,0,31,31},radial,radial.sample(0,31,31));
	CHECK(pixels[15*180+15]!=pixels[0]);
	styleBox(&graph,{0,0,31,31},conic,conic.sample(0,31,31));
	CHECK(pixels[15]!=pixels[30*180+15]);
	puts("WIDGET_STYLE_OK");
	return 0;
}
