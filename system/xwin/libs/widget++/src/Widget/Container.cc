#include <Widget/Container.h>
#include <Widget/RootWidget.h>
#include <Widget/WidgetWin.h>

namespace Ewok {

void Container::layoutV() {
	int asize = area.h;
	int anum = 0;
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->visible) {
			if(wd->fixed)
				asize -= wd->area.h;
			else
				anum++;
		}
		wd = wd->next;
	}
	if(asize < 0)
		asize = 0;
	else if(anum > 0)
		asize = (float)asize / (float)anum;

	wd = children;
	int h = 0;
	while(wd != NULL) {
		if(wd->visible) {
			int wh = asize;
			if(wd->fixed)
				wh = wd->area.h;
			wd->setArea(0, h, area.w, wh);
			h += wh;//wd->area.h;
		}
		wd = wd->next;
	}
}

void  Container::layoutH() {
	int asize = area.w;
	int anum = 0;
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->visible) {
			if(wd->fixed)
				asize -= wd->area.w;
			else
				anum++;
		}
		wd = wd->next;
	}
	if(asize < 0)
		asize = 0;
	else if(anum > 0)
		asize = (float)asize / (float)anum;

	wd = children;
	int w = 0;
	while(wd != NULL) {
		if(wd->visible) {
			int ww = asize;
			if(wd->fixed)
				ww = wd->area.w;
			wd->setArea(w, 0, ww, area.h);
			w += wd->area.w;
		}
		wd = wd->next;
	}
}

void  Container::layoutO() {
	Widget* wd = children;
	while(wd != NULL) {
		wd->setArea(0, 0, area.w, area.h);
		wd = wd->next;
	}
}

bool  Container::has(Widget* w) {
	Widget* wd = children;
	while(wd != NULL) {
		if(wd == w)
			return true;
		if(wd->isContainer() && ((Container*)wd)->has(w))
			return true;
		wd = wd->next;
	}
	return false;
}

void  Container::onLayout() {
}

void  Container::layout() {
	if(area.w <= 0 || area.h <= 0) {
		return;
	}

	if(type == FIXED) {
		onLayout();
		return;
	}
	bool useStyles=hasStyle();
	if(styledTree && !useStyles)
		for(Widget* child=children; child; child=child->next)
			if(child->hasStyle()) { useStyles=true; break; }
	if(useStyles && (type == VERTICAL || type == HORIZONTAL)) {
		if(arranging) return;
		arranging = true;
		layoutStyled();
		arranging = false;
	}
	else if(type == VERTICAL)
		layoutV();
	else if(type == HORIZONTAL)
		layoutH();
	else if(type == OVERLAP)
		layoutO();
	onLayout();
}

void  Container::onResize() {
	if(beRoot && styledTree) relayoutStyles();
	else layout();
}

bool  Container::onEvent(xevent_t* ev) {
	if(disabled)
		return false;
	Widget* wd = childrenEnd;
	while(wd != NULL) {
		if(wd->onEvent(ev)) {
			return true;
		}
		wd = wd->prev;
	}
	return false;
}

void  Container::add(Widget* child) {
	child->father = this;
	if(child->styledTree)
		for(Widget* p=this; p; p=p->father) p->styledTree=true;
	if(childrenEnd != NULL) {
		childrenEnd->next = child;
		child->prev = childrenEnd;
	}
	else
		children = child;
	childrenEnd = child;
	num++;
	child->onAdd();
	if(styledTree) if(auto root=getRoot()) root->syncStyles();

	layout();
}

void  Container::doTimer(uint32_t fps, uint32_t timerSteps) {
	Widget::doTimer(fps, timerSteps);

	Widget* wd = children;
	while(wd != NULL) {
		wd->doTimer(fps, timerSteps);
		wd = wd->next;
	}
}

void  Container::repaint(graph_t* g, XTheme* theme) {
	if(!visible)
		return;
	if(this->themePrivate != NULL)
		theme = this->themePrivate;
	else if(theme == NULL) {
		WidgetWin* win = getWin();
		if(win != NULL)
			theme = win->getTheme();
	}
	if(g == NULL || theme == NULL)
		return;

	RootWidget* root = getRoot();
	bool partial = (root != NULL && root->isPartialRepaint() && !root->isDmgFull());
	grect_t r = getRootArea();
	grect_t clip = r;
	if(partial) {
		if(!root->hasDamage() || !grect_insect(&root->getDamage(), &clip))
			return;   /* outside the damage: stay dirty for a later frame */
	}

	if(dirty) {
		graph_set_clip(g, clip.x, clip.y, clip.w, clip.h);
		onRepaint(g, theme, r);
	}

	Widget* wd = children;
	while(wd != NULL) {
		if(dirty)
			wd->dirty = true;
		if(partial) {
			grect_t wa = wd->getRootArea(false);
			if(wd->isVisible() && grect_insect(&clip, &wa))
				wd->repaint(g, theme);
		}
		else {
			wd->repaint(g, theme);
		}
		wd = wd->next;
	}
	dirty = false;
}

Widget* Container::getChild(uint32_t id) {
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->id != 0 && wd->id == id)
			return wd;

		if(wd->isContainer()) {
			Widget* w = ((Container*)wd)->getChild(id);
			if(w != NULL)
				return w;
		}
		wd = wd->next;
	}
	return NULL;
}

Widget* Container::getChild(const string& name) {
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->name == name)
			return wd;

		if(wd->isContainer()) {
			Widget* w = ((Container*)wd)->getChild(name);
			if(w != NULL)
				return w;
		}
		wd = wd->next;
	}
	return NULL;
}

Container::Container() {
	beContainer = true;
	arranging = false;
	children = NULL;
	childrenEnd = NULL;
	type = HORIZONTAL;
	alpha = true;
	num = 0;
}

void  Container::setType(uint8_t type) {
	this->type = type;
	layout();
}

void Container::setAttr(const string& attr, json_var_t*value) {
	Widget::setAttr(attr, value);
	if(attr == "layout") {
		string str = json_var_get_str(value);
		if(str == "horizontal")
			setType(HORIZONTAL);
		else if(str == "verticle")
			setType(VERTICAL);
		else if(str == "fixed")
			setType(FIXED);
		else if(str == "overlap")
			setType(OVERLAP);
	}
}

void  Container::clear() {
	RootWidget* root = getRoot();
	Widget* wd = children;
	while(wd != NULL) {
		Widget* next = wd->next;
		if(root != NULL)
			root->release(wd);
		delete wd;
		wd = next;
	}
	children = NULL;
	childrenEnd = NULL;
	num = 0;
}

Container::~Container() {
	clear();
}
}

namespace Ewok {

void Container::pointerStyles(xevent_t* ev) {
	if(!visible || disabled || !styledTree) return;
	pointerStyle(ev);
	for(Widget* w=children;w;w=w->next) {
		if(w->beContainer) static_cast<Container*>(w)->pointerStyles(ev);
		else if(w->binding) w->pointerStyle(ev);
	}
}

void Container::relayoutStyles() {
	if(!styledTree) return;
	layout();
	for(Widget* w=children;w;w=w->next)
		if(w->beContainer) static_cast<Container*>(w)->relayoutStyles();
}

static int positive(int n) { return n<0 ? 0 : n; }
static int boundSize(int n,int min,int max) {
	if(max>=0 && n>max) n=max;
	return positive(n<min ? min : n);
}

// Two passes over visible children. Fixed dimensions and outer margins
// consume space before the remaining length is divided among flexible items.
void Container::layoutStyled() {
	const Style* p = computedStyle();
	bool row = p && p->row>=0 ? p->row!=0 : type==HORIZONTAL;
	int edge = p ? positive(p->borderWidth) : 0;
	int left = edge+(p ? positive(p->paddingLeft) : 0);
	int top = edge+(p ? positive(p->paddingTop) : 0);
	int w = positive(area.w-left-edge-(p ? positive(p->paddingRight) : 0));
	int h = positive(area.h-top-edge-(p ? positive(p->paddingBottom) : 0));
	int gap = p ? positive(p->gap) : 0;
	int align = p ? p->align : -1, justify = p ? p->justify : -1;
	if(p && p->columns>0 && num>0) {
		int count=0;
		for(Widget* child=children;child;child=child->next)
			if(child->visible) ++count;
		if(!count) return;
		int cols=p->columns, rows=(count-1)/cols+1;
		int cw=positive(w-(cols-1)*gap);
		int ch=positive(h-(rows-1)*gap);
		int i=0;
		for(Widget* child=children; child; child=child->next) {
			if(!child->visible) continue;
			int col=i%cols, line=i/cols;
			int x=cw*col/cols, y=ch*line/rows;
			int width=cw*(col+1)/cols-x, height=ch*(line+1)/rows-y;
			x+=left+col*gap;
			y+=top+line*gap;
			const Style* s=child->computedStyle();
			if(s) {
				x+=positive(s->marginLeft);
				y+=positive(s->marginTop);
				width-=positive(s->marginLeft)+positive(s->marginRight);
				height-=positive(s->marginTop)+positive(s->marginBottom);
				width=boundSize(s->width>=0?s->width:width,s->minWidth,s->maxWidth);
				height=boundSize(s->height>=0?s->height:height,s->minHeight,s->maxHeight);
			}
			child->setArea(x,y,width,height);
			++i;
		}
		return;
	}
	int length = row ? w : h, breadth = row ? h : w;
	int count=0, flex=0, available=length;
	for(int pass=0;pass<=1;pass++) {
		int pos = row ? left : top;
		if(pass && !flex && available>0) {
			if(justify==Style::Center) pos+=available/2;
			else if(justify==Style::End) pos+=available;
			else if(justify==Style::Between && count>1) gap+=available/(count-1);
			else if(justify==Style::Evenly && count) {
				pos+=available/(count+1);
				gap+=available/(count+1);
			}
			else if(justify==Style::Around && count) {
				pos+=available/count/2;
				gap+=available/count;
			}
		}
		for(Widget* child=children; child; child=child->next) {
			if(!child->visible) continue;
			const Style* s=child->computedStyle();
			int before=0,after=0,start=0,end=0,main=-1,cross=-1;
			if(s) {
				before=positive(row?s->marginLeft:s->marginTop);
				after=positive(row?s->marginRight:s->marginBottom);
				start=positive(row?s->marginTop:s->marginLeft);
				end=positive(row?s->marginBottom:s->marginRight);
				main=row?s->width:s->height;
				cross=row?s->height:s->width;
			}
			if(main==-2) main=positive(length-before-after);
			if(main<0 && child->fixed) main=row?child->area.w:child->area.h;
			if(main>=0 && s) main=boundSize(main,row?s->minWidth:s->minHeight,row?s->maxWidth:s->maxHeight);
			int weight=s && s->flex>0 ? s->flex : 1;
			if(!pass) {
				if(count++) available-=gap;
				available-=before+after;
				if(main<0) flex+=weight;
				else available-=main;
				continue;
			}
			if(main<0) {
				main=flex ? (int)((int64_t)positive(available)*weight/flex) : 0;
				if(s) main=boundSize(main,row?s->minWidth:s->minHeight,row?s->maxWidth:s->maxHeight);
				flex-=weight;
				available-=main;
			}
			int room=positive(breadth-start-end);
			if(cross<0) cross=room;
			if(s) cross=boundSize(cross,row?s->minHeight:s->minWidth,row?s->maxHeight:s->maxWidth);
			int offset=(row?top:left)+start;
			if(align==Style::Center) offset+=(room-cross)/2;
			if(align==Style::End) offset+=room-cross;
			pos+=before;
			if(row) child->setArea(pos,offset,main,cross);
			else child->setArea(offset,pos,cross,main);
			pos+=main+after+gap;
		}
	}
}
}
