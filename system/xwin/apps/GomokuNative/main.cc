#include "Game.h"
#include <x++/X.h>
#include <Widget/WidgetX.h>
#include <Widget/Label.h>
#include <Widget/LabelButton.h>
#include <Widget/Blank.h>
#include <ewoksys/kernel_tic.h>
#include <stdio.h>
#include <stdlib.h>

using namespace Ewok;

namespace {
int rounded(double v) { return int(v + .5); }

void disk(graph_t* g, double x, double y, double radius, uint32_t color) {
    int r = rounded(radius);
    if (r < 1) r = 1;
    graph_fill_round(g, rounded(x)-r, rounded(y)-r, 2*r, 2*r, r, color);
}

void stone(graph_t* g, int x, int y, double r, int side) {
    bool black = side == 1;
    disk(g,x,y,r,black ? 0xff101714 : 0xffbda989);
    disk(g,x,y-r*.07,r*.91,black ? 0xff1d2423 : 0xffe1dcd1);
    disk(g,x-r*.08,y-r*.17,r*.76,black ? 0xff2b3332 : 0xfff7f5eb);
    disk(g,x-r*.2,y-r*.33,r*.48,black ? 0xff3b4343 : 0xffffffff);
    if (black) disk(g,x-r*.27,y-r*.46,r*.16,0xff626967);
}

class Badge : public Widget {
    const Game& game;
    bool logo;
    void onRepaint(graph_t* g, XTheme* theme, const grect_t& a) override {
        if (logo) {
            paintStyle(g,theme,a);
            stone(g,a.x+rounded(.61*a.w),a.y+rounded(.39*a.h),.26*a.w,2);
            stone(g,a.x+rounded(.38*a.w),a.y+rounded(.63*a.h),.27*a.w,1);
        } else {
            stone(g,a.x+a.w/2,a.y+a.h/2,.45*a.w,game.over()?game.board[game.last]:1+game.count%2);
        }
    }
public:
    Badge(const Game& game,bool logo): game(game),logo(logo) {
        if (logo) setClass("rounded-lg bg-[#193f36]");
    }
};

class Board : public Widget {
    const Game& game;
    void onRepaint(graph_t* g, XTheme*, const grect_t& a) override {
        int w=a.w;
        if (w<32) return;
        double p=w/16.;
        auto at=[p](int n){ return rounded((n+1)*p); };
        auto rect=[&](int x,int y,int width,int height,int r,uint32_t color) {
            graph_fill_round(g,a.x+x,a.y+y,width,height,r,color);
        };
        rect(0,0,w,w,rounded(.4*p),0xffab7043);
        rect(1,1,w-2,w-2,rounded(.39*p),0xffffe1a4);
        rect(2,3,w-4,w-6,rounded(.36*p),0xffedc384);
        for (int i=1;i<85;i++)
            rect(rounded(w*(.05+(i*19%39)/80.)),w*i/86,rounded(w*(.08+(i*37%43)/123.)),1,0,
                 i%2 ? 0xffefc789 : 0xffeabf80);
        int edge=at(0), span=at(14)-edge+1;
        // Keep the grid legible when QEMU scales the framebuffer down.
        int line=w/256;
        if (line<3) line=3;
        int half=line/2;
        for (int i=0;i<15;i++) {
            uint32_t color=i==0 || i==14 ? 0xff754b2b : 0xff946a40;
            rect(edge-half,at(i)-half,span+line-1,line,0,color);
            rect(at(i)-half,edge-half,line,span+line-1,0,color);
            if (!(i%2)) {
                rect(at(i)-1,rounded(p*.42),3,3,1,0xffb68652);
                rect(at(i)-1,w-rounded(p*.42),3,3,1,0xffb68652);
            }
        }
        const int stars[]={48,56,112,168,176};
        for (int i:stars) disk(g,a.x+at(i%15),a.y+at(i/15),p*.105,0xff694228);
        int r=rounded(.42*p);
        for (int i=0;i<225;i++) {
            int side=game.board[i], x=a.x+at(i%15), y=a.y+at(i/15);
            if (i==game.hint) {
                disk(g,x,y,r,0xff157864);
                disk(g,x,y,r*.75,0xfff9e5ba);
                disk(g,x,y,r*.32,0xff157864);
            } else if (side) {
                disk(g,x+1,y+rounded(r*.17),r,0xffbb8a55);
                if (game.winning[i]) disk(g,x,y,p*.5,0xffe95629);
                stone(g,x,y,r,side);
                if (i==game.last || game.winning[i])
                    disk(g,x,y,r*.24,side==1 ? 0xffff8b60 : 0xffdb4420);
            }
        }
    }
    bool onMouse(xevent_t*) override { return true; }
public:
    explicit Board(const Game& game):game(game) {}
    int hit(int x,int y) {
        auto p=getInsidePos(x,y);
        if (area.w<32) return -1;
        int col=rounded(p.x*16./area.w)-1, row=rounded(p.y*16./area.w)-1;
        return col>=0 && col<15 && row>=0 && row<15 ? row*15+col : -1;
    }
};

class Match : public RootWidget {
    Game game;
    uint64_t due=0;
    Board* board=new Board(game);
    Badge* logo=new Badge(game,true);
    Badge* turn=new Badge(game,false);
    Blank *shadow=new Blank, *banner=new Blank, *rule=new Blank, *levels=new Blank, *sides=new Blank;
    Label *title=new Label("Gomoku"), *status=new Label, *moves=new Label, *player=new Label,
          *difficulty=new Label("AI difficulty"), *color=new Label("Play as"),
          *help=new Label("Five in a row wins");
    enum Action { Easy, Medium, Hard, Black, White, Undo, Hint, NewGame, Cancel, Restart, Actions };
    LabelButton* buttons[Actions];
    double scale=1;
    int px(double n) const { return rounded(n*scale); }

    void click(Widget* widget,xevent_t* e) {
        if (e->type!=XEVT_MOUSE || e->state!=MOUSE_STATE_CLICK || e->value.mouse.button!=MOUSE_BUTTON_LEFT) return;
        if (widget==board) {
            game.play(board->hit(e->value.mouse.x,e->value.mouse.y));
        } else {
            int action=widget->getID();
            switch (action) {
                case Easy: case Medium: case Hard: game.setLevel(action); break;
                case Black: case White:
                    if (game.human==action-Black+1) game.cancel();
                    else game.request(action-Black+1);
                    break;
                case Undo: game.undo(); break;
                case Hint: game.toggleHint(); break;
                case NewGame: game.request(game.human); break;
                case Cancel: game.cancel(); break;
                case Restart: game.confirm(); break;
            }
        }
        if (!game.thinking()) due=0;
        else if (!due || (widget!=board && widget->getID()==Restart)) due=kernel_tic_ms(0)+360;
        sync();
    }
    void onTimer(uint32_t,uint32_t) override {
        if (!due || kernel_tic_ms(0)<due) return;
        due=0;
        if (game.thinking()) {
            game.reply();
            sync();
        }
    }
    void onResize() override {
        RootWidget::onResize();
        sync();
    }
    void sync() {
        bool wide=area.w>area.h*1.1;
        double sx=area.w/(wide?870.:480.), sy=area.h/(wide?610.:640.);
        scale=sx<sy?sx:sy;
        int left=(area.w-px(wide?830:448))/2, top=(area.h-px(wide?570:624))/2;
        int size=wide?570:448, panel=wide?250:448, half=(panel-12)/2;
        int y=wide?430:580;
        shadow->setArea(left,top+px(wide?4:64),px(size),px(size));
        board->setArea(left,top+px(wide?0:60),px(size),px(size));
        left+=px(wide?580:0);
        auto box=[&](Widget* widget,double x,double y,double w,double h) {
            widget->setArea(left+px(x),top+px(y),px(w),px(h));
        };
        auto style=[&](Widget* widget,int size,const char* classes) {
            char buffer[256];
            snprintf(buffer,sizeof buffer,"text-[%dpx] %s",px(size),classes);
            widget->setClass(buffer);
        };
        auto label=[&](Label* item,int x,int y,int w,int size,const char* classes) {
            style(item,size,classes);
            box(item,x,y,w,size+7);
        };
        box(logo,0,wide?12:6,42,42);
        label(title,53,wide?16:10,wide?180:100,wide?24:21,"text-left text-[#193f36] font-bold");
        banner->setClass(game.over()?"rounded-lg bg-[#994324]":"rounded-lg bg-[#193f36]");
        int bx=wide?0:156, by=wide?80:5;
        box(banner,bx,by,wide?250:292,wide?112:44);
        box(turn,bx+(wide?17:11),by+(wide?19:9),26,26);
        status->setLabel(game.pending?"Restart?":game.winner?(game.winner==game.human?"You win!":"AI wins"):
                         game.over()?"Draw":game.thinking()?"AI thinking":game.hint>=0?"Hint shown":"Your turn");
        label(status,bx+(wide?54:46),by+(wide?18:10),wide?187:145,wide?19:16,"text-left text-[#faf8ef] font-bold");
        char count[24];
        snprintf(count,sizeof count,"Move %d",game.count);
        moves->setLabel(count);
        label(moves,bx+(wide?150:193),by+(wide?73:11),90,14,"text-center text-[#ffe2a6]");
        Widget* extras[]={rule,player,difficulty,color,help};
        for (auto item:extras) wide?item->show():item->hide();
        if (wide) {
            box(rule,18,139,214,1);
            player->setLabel(game.human==1?"You play black":"You play white");
            label(player,18,153,131,13,"text-left text-[#d9e5d9]");
            label(difficulty,0,216,190,15,"text-left text-[#64756a] font-bold");
            label(color,0,316,190,15,"text-left text-[#64756a] font-bold");
            label(help,0,547,panel,13,"text-center text-[#64756a]");
        }
        for (int i=Undo;i<Actions;i++)
            if ((i>=Cancel)==bool(game.pending)) buttons[i]->show(); else buttons[i]->hide();
        auto button=[&](int i,double x,double y,double w,int h,const char* classes,bool enabled=true) {
            auto b=buttons[i];
            box(b,x,y,w,h);
            enabled?b->enable():b->disable();
            char buf[192];
            snprintf(buf,sizeof buf,"rounded-lg text-center font-bold %s",enabled?classes:"bg-[#e7e8df] text-[#98a299]");
            style(b,w<75?13:15,buf);
        };
        auto options=[&](Widget* group,int first,int n,int value,int x,int y,int w) {
            box(group,x,y,w,42);
            double step=(w-6.)/n;
            for (int i=0;i<n;i++)
                button(first+i,x+3+i*step,y+3,step,36,i==value?
                    "bg-[#16755d] text-[#faf8ef] active:bg-[#193f36]":
                    "bg-[#e3e9df] text-[#64756a] hover:bg-[#d2e1d7] active:bg-[#bdd7c7]");
        };
        options(levels,Easy,3,game.level,0,wide?248:523,wide?250:half);
        options(sides,Black,2,(game.pending?game.pending:game.human)-1,wide?0:half+12,wide?348:523,wide?250:half);
        const char* soft="bg-[#dceae1] text-[#193f36] hover:bg-[#cce4d6] active:bg-[#b2d8c3]";
        if (game.pending) {
            button(Cancel,0,y,half,44,soft);
            button(Restart,half+12,y,half,44,"bg-[#a24b2a] text-[#faf8ef] active:bg-[#853718]");
        } else {
            buttons[Hint]->setLabel(game.hint<0?"Hint":"Hide hint");
            buttons[NewGame]->setLabel(game.over()?"Play again":"New game");
            button(Undo,0,y,wide?half:116,44,soft,game.canUndo());
            button(Hint,wide?half+12:128,y,wide?half:116,44,soft,!game.over()&&!game.thinking());
            button(NewGame,wide?0:256,wide?486:y,wide?250:192,44,
                   "bg-[#193f36] text-[#faf8ef] hover:bg-[#205b4f] active:bg-[#16755d]");
        }
        update();
    }
public:
    Match() {
        setType(Container::FIXED);
        setClass("bg-[#faf8ef]");
        shadow->setClass("bg-[#d2bf9e] rounded-2xl");
        rule->setClass("bg-[#66847b]");
        levels->setClass("bg-[#e3e9df] rounded-lg");
        sides->setClass("bg-[#e3e9df] rounded-lg");
        auto event=[](Widget* w,xevent_t* e,void* context){ static_cast<Match*>(context)->click(w,e); };
        board->setEventFunc(event,this);
        Widget* widgets[]={shadow,board,logo,title,banner,turn,status,moves,rule,player,difficulty,color,help,levels,sides};
        for (auto widget:widgets) add(widget);
        const char* names[]={"Easy","Medium","Hard","Black","White","Undo","Hint","New game","Cancel","Restart"};
        for (int i=0;i<Actions;i++) {
            buttons[i]=new LabelButton(names[i]);
            buttons[i]->setID(i);
            buttons[i]->setEventFunc(event,this);
            add(buttons[i]);
        }
    }
};
}

int main() {
    srand((unsigned)kernel_tic_ms(0));
    X x;
    WidgetWin win;
    grect_t d;
    if (!X::getDesktopSpace(d,0)) return 1;
    int top=x_hidpi_size(32)-d.y;
    top=(top>0?top:0)+x_hidpi_size(40);
    int availW=d.w-2*x_hidpi_size(8), availH=d.h-top-2*x_hidpi_size(8);
    int w=availW<480?availW:480, h=availH<640?availH:640;
    if (w<=0 || h<=0) return 1;
    win.setRoot(new Match);
    if (!win.open(&x,-1,d.x+(d.w-w)/2,d.y+top+(d.h-top-h)/2,w,h,"Gomoku Native",XWIN_STYLE_NORMAL,false)) return 1;
    win.setTimer(15);
    win.setVisible(true);
    puts("GOMOKU_NATIVE_READY");
    fflush(stdout);
    widgetXRun(&x,&win);
    return 0;
}
