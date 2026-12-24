#pragma once
#include <math.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/proto.h>

// Small independent surface so the transparent area above the shelf never
// intercepts clicks intended for a document behind it.
class DockHint: public XWin {
public:
	string text;
	DockHint() {theme.setFont("Roboto-Medium",16);}
	int size = 16;

	void onRepaint(graph_t* g) override {
		graph_clear(g, 0);
		graph_fill_round(g, 0, 0, g->w, g->h, size/2, 0xf3292841);
		uint32_t w, h;
		font_text_size(text.c_str(), theme.getFont(), size, &w, &h);
		graph_draw_text_font(g, (g->w-(int)w)/2, (g->h-(int)h)/2, text.c_str(),
			theme.getFont(), size, 0xffffffff);
	}
};

class Dock: public XWin {
	static int min(int a,int b){return a<b?a:b;}
	static int max(int a,int b){return a>b?a:b;}
	struct Tile {
		string name, command;
		graph_t *icon = NULL, *large = NULL;
		int center;
		graph_t* frames[11] = {};
		int step = 0;
		float from = 0, target = 0;
		uint64_t start = 0;

		// Slight overshoot on entry. Reversing starts from the current
		// presentation size, including when crossing adjacent tiles.
		void aim(float next, uint64_t now) {
			if(target==next) return;
			from=step;
			target=next;
			start=now;
		}
		bool tick(uint64_t now) {
			if(!start) return false;
			float t=(now-start)/240.f;
			if(t>=1) {t=1; start=0;}
			float u=1-t;
			float eased=1-u*u*((target>from ? 2.7f : 1.f)*u-(target>from ? 1.7f : 0.f));
			int before=step;
			step=(int)(from+(target-from)*eased+.5f);
			return step!=before;
		}
		graph_t* image() {
			if(step<=0 || !large) return icon;
			if(step>=10) return large;
			if(!frames[step])
				frames[step]=graph_scalef_smooth(large, .87f+.013f*step);
			return frames[step]?frames[step]:icon;
		}
	};
	Tile tiles[ITEM_MAX];
	int count = 0, pitch, selected = -1;
	int width, height, margin, gap, separator = 0;
	bool pressed = false;
	uint64_t lastMove = 0;
	grect_t desk;
	DockHint hint;

	// Render a thin glass rim and a progressively darker translucent surface.
	void surface(graph_t *g) {
		const int inset = pitch/12, top = pitch/7;
		int radius = pitch*29/100;
		for(int y=0; y<height; y++) {
			int dy = max(max(top+radius-y, y-(height-1-inset-radius)), 0);
			int a = 104 - 40*y/height;
			for(int x=0; x<width; x++) {
				int dx = max(max(inset+radius-x, x-(width-1-inset-radius)), 0);
				float d = dx && dy ? sqrtf(dx*dx+dy*dy) : dx+dy;
				float edge = radius-d;
				uint32_t pixel;
				if(edge < -1) {
					int shadow = max(0, 56+(int)(edge*8));
					pixel = ((uint32_t)shadow<<24)|0x100d25;
				} else if(edge < 1) {
					pixel = ((uint32_t)((edge+1)*0.5f*(190-90*y/height))<<24)|0xf5f4ff;
				} else {
					pixel = ((uint32_t)a<<24)|0xe1e9ff;
				}
				g->buffer[y*g->w+x]=pixel;
			}
		}
		if(separator) {
			int x=tiles[separator].center-(pitch+gap)/2;
			for(int y=top+pitch/5;y<height-inset-pitch/5;y++)
				g->buffer[y*g->w+x]=0x78ffffff;
		}
	}

	int hit(gpos_t p) {
		if(p.y<pitch/9 || p.y>=height-pitch/12) return -1;
		for(int i=0;i<count;i++)
			if(abs(p.x-tiles[i].center)<=pitch/2) return i;
		return -1;
	}

	void select(int i, bool down) {
		lastMove=kernel_tic_ms(0);
		if(i==selected && pressed==down) return;
		pressed=down;
		selected=i;
		for(int j=0;j<count;j++) {
			int distance=abs(i-j);
			tiles[j].aim(i<0 || down ? 0 : distance==0 ? 10 : distance==1 ? 4 : 0,lastMove);
		}
		if(i<0 || down) {
			hint.setVisible(false);
		} else {
			hint.text=tiles[i].name;
			int w=hint.size*10;
			gpos_t p=getScreenPos(tiles[i].center,0);
			hint.moveTo(max(desk.x,min(p.x-w/2,desk.x+desk.w-w)),p.y-hint.size*2-5);
			hint.setVisible(true);
			hint.repaint();
		}
		repaint();
	}

	void onEvent(xevent_t* ev) override {
		if(ev->type!=XEVT_MOUSE) return;
		int i=hit(getInsidePos(ev->value.mouse.x,ev->value.mouse.y));
		if(ev->state==MOUSE_STATE_CLICK && ev->value.mouse.button==MOUSE_BUTTON_LEFT) {
			select(-1,false);
			if(i>=0) x_exec(tiles[i].command.c_str());
		} else select(i,ev->state==MOUSE_STATE_DOWN || ev->state==MOUSE_STATE_DRAG);
	}

	void onRepaint(graph_t* g) override {
		if(g->w!=width || g->h!=height) return;
		surface(g);
		for(int i=0;i<count;i++) {
			Tile& t=tiles[i];
			graph_t* image=t.image();
			if(!image) continue;
			int y=(height-image->h)/2+pitch/32;
			y-=pitch*t.step/110;
			graph_blt_alpha(image,0,0,image->w,image->h,g,t.center-image->w/2,y,
				image->w,image->h,(i==selected && pressed)?165:255);
		}
	}

	// libx has no leave event. Query only while hovering and the pointer is idle.
	static void idle(void* data) {
		auto* dock=static_cast<Dock*>(data);
		uint64_t now=kernel_tic_ms(0);
		if(dock->selected>=0 && now-dock->lastMove>=65) {
			dock->lastMove=now;
			proto_t out;
			PF->init(&out);
			if(dev_cntl("/dev/x",X_DCNTL_GET_POINTER,NULL,&out)==0 && proto_read_int(&out)==1) {
				int x=proto_read_int(&out);
				int y=proto_read_int(&out);
				if(dock->hit(dock->getInsidePos(x,y))<0)
					dock->select(-1,false);
			}
			PF->clear(&out);
			now=kernel_tic_ms(0);
		}
		bool changed=false;
		for(int i=0;i<dock->count;i++)
			changed |= dock->tiles[i].tick(now);
		if(changed) dock->repaint();
		usleep(16000);
	}

public:
	~Dock() {
		for(int i=0;i<count;i++) {
			for(auto* frame:tiles[i].frames) if(frame) graph_free(frame);
			if(tiles[i].icon) graph_free(tiles[i].icon);
			if(tiles[i].large) graph_free(tiles[i].large);
		}
	}

	bool launch(X& session, int bottomMargin) {
		if(!X::getDesktopSpace(desk,0)) return false;
		int n=0;
		char* raw=(char*)vfs_readfile("/usr/x/xlauncher/dock.json",&n);
		if(!raw) return false;
		raw[n]=0;
		json_var_t* cfg=json_parse_str(raw);
		free(raw);
		if(!cfg) return false;
		json_var_t* apps=json_get_obj(cfg,"apps");
		int entries=apps?json_var_array_size(apps):0;
		for(int i=0;i<entries && count<ITEM_MAX;i++) {
			json_var_t* entry=json_var_array_get_var(apps,i);
			if(!entry) continue;
			const char* app=json_get_str(entry,"app");
			const char* label=json_get_str(entry,"label");
			if(!app || !label) continue;
			string command=string("/apps/")+app+"/"+app;
			if(access(command.c_str(),R_OK)!=0) continue;
			if(json_get_int_def(entry,"separator",0)) separator=count;
			Tile& tile=tiles[count++];
			tile.name=label;
			tile.command=command;
			const char* args=json_get_str(entry,"args");
			if(args && *args) tile.command=command+" "+args;
		}
		if(!count) {json_var_unref(cfg);return false;}
		pitch=min(min(100,max(48,desk.w/25)),(desk.w-12)/(count+1));
		if(pitch<20) {json_var_unref(cfg);return false;}
		margin=pitch/5;
		gap=separator ? pitch/5 : 0;
		width=2*margin+pitch*count+gap;
		height=pitch*5/4;
		for(int i=0;i<count;i++) {
			Tile& t=tiles[i];
			t.center=margin+i*pitch+pitch/2+(i>=separator?gap:0);
			string path=t.command.substr(6);
			path=path.substr(0,path.find('/'));
			char icon[FS_FULL_NAME_MAX+1];
			x_get_theme_fname(X_THEME_ROOT,path.c_str(),"icon.png",icon,FS_FULL_NAME_MAX);
			string file=icon;
			if(access(icon,R_OK)!=0) file=string("/apps/")+path+"/res/icon.png";
			t.icon=get_icon(file.c_str(),pitch*87/100);
			t.large=get_icon(file.c_str(),pitch);
		}
		json_var_unref(cfg);
		setAlpha(true);
		hint.setAlpha(true);
		hint.size=max(12,pitch/5);
		if(!open(&session,-1,desk.x+(desk.w-width)/2,
			desk.y+desk.h-height-max(0,bottomMargin),width,height,"xlauncher",
			XWIN_STYLE_SYSTOP|XWIN_STYLE_SPRITE|XWIN_STYLE_LAUNCHER|XWIN_STYLE_NO_FOCUS|XWIN_STYLE_FROST)) return false;
		// Publish the resolved layout once, after filtering unavailable
		// applications. The compositor never needs to open dock.json.
		proto_t layout;
		PF->init(&layout);
		for(int i=0;i<count && i<X_DOCK_MAX;i++) {
			xdock_tile_t tile={};
			strncpy(tile.command,tiles[i].command.c_str(),X_APP_NAME_MAX-1);
			int size=pitch*87/100;
			tile.rect={tiles[i].center-size/2,(height-size)/2+pitch/32,size,size};
			PF->add(&layout,&tile,sizeof(tile));
		}
		dev_cntl("/dev/x",X_DCNTL_DOCK_TILES,&layout,NULL);
		PF->clear(&layout);
		if(!hint.open(&session,-1,0,0,hint.size*10,hint.size*2,"Dock label",
			XWIN_STYLE_SYSTOP|XWIN_STYLE_SPRITE|XWIN_STYLE_NO_FOCUS|XWIN_STYLE_LAZY,false)) return false;
		session.run(idle,this);
		return true;
	}
};
