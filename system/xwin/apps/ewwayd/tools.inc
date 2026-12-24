/* Trusted, seat-only tools. No clipboard contents or capture commands
 * cross the resident protocol or desktop command interface. */
#include "productivity.h"
#include "capture.h"
#define T18(en,zh) (resident_chinese ? (zh):(en))
static int theme_result,session_result;
static int clip_page;
static char formula[25],answer[32];
static int solved;

void tools_secure(void) {
    help_open=tool=pressed=0;
    clip_clear(&text_store);
    memset(formula,0,sizeof(formula));
    memset(answer,0,sizeof(answer));
    solved=0;
}

static void tools_show(int page) {
    if(shell_blocked() || !p17_enabled()) return;
    help_open=clip_page=0;
    p17_context_dismiss();
    palette_open(0);
    tool=page;
    redraw=1;
    if(page==TOOL_SESSION) {
        session_result=0;
        klog("P20_MENU open\n");
    }
    if(page==TOOL_PLUGINS) {
        theme_result=0;
        klog("P19_MENU open\n");
    }
    if(page==TOOL_MENU) klog("P18_TOOLS open\n");
    if(page==TOOL_CLIPS) klog("P18_HISTORY count=%d paused=%d\n",text_store.count,text_store.paused);
    if(page==TOOL_CALC) klog("P18_CALC open\n");
}

static void tool_choose(int action) {
    if(shell_blocked()) return;
    redraw=1;
    tool=0;
    if(action>=1 && action<=5) capture_begin(action);
    else if(action==6) tools_show(TOOL_CLIPS);
    else if(action==7) tools_show(TOOL_CALC);
    else if(action==8) shell_request(EW_APP_files);
    else if(action==9) palette_open(RS_NOTICES);
}

static void history_choose(int item) {
    if(shell_blocked()) return;
    redraw=1;
    if(item<4) {
        int slot=item+clip_page*4;
        if(slot<text_store.count) {
            memcpy(text_store.current,text_store.items[slot],CLIP_BYTES);
            klog("P18_HISTORY selected\n");
            tool=0;
        }
        return;
    }
    if(item==4) text_store.paused^=1;
    if(item==5) clip_clear(&text_store);
    if(item==6 && text_store.count>4) { clip_page^=1; return; }
    tools_show(TOOL_CLIPS);
}

static void calculate(char ch) {
    if(shell_blocked()) return;
    redraw=1;
    if(ch=='=' || ch=='C') {
        solved=quick_solve(formula,answer) ? 1:-1;
        if(ch=='C' && solved==1) {
            clip_put(&text_store,answer,EW_APP_calc);
            klog("P18_CALC copied\n");
            tool=0;
        }
        return;
    }
    if(solved==1 && strchr("+-*/",ch)) strcpy(formula,answer);
    else if(solved && ch!='<') formula[0]=0;
    solved=0;
    int n=strlen(formula);
    if(ch=='X') formula[0]=0;
    else if(ch=='<') { if(n) formula[n-1]=0; }
    else if(n+1<(int)sizeof(formula)) { formula[n]=ch; formula[n+1]=0; }
}

/* All mutating operations require a local seat event, never an action
 * emitted by a resident display list or a desktop protocol request. */
static void plugin_command(int op) {
    if(tool!=TOOL_PLUGINS || shell_blocked() || op<1 || op>9) return;
    int ok=op==9 ? plugins_allowed(PL_THEME) && plugin_theme_toggle():plugins_action(op);
    theme_result=op==9 ? (ok ? 1:-1):0;
    klog("P19_COMMAND op=%d ok=%d\n",op,!!ok);
    redraw=1;
}

static void plugin_panel(graph_t *g,int x,int y) {
    const ew_theme_t *t=theme_current();
    const plugin_t *p=plugins_get();
    int w=ui_width()>600 ? 576:ui_width()-24;
    int row=ui_height()<388 ? 48:60;
    int h=184+3*row,left=(ui_width()-w)/2,top=(ui_height()-h)/2;
    if(g) {
        ui_round(g,left,top+5,w,h,t->radius,chrome_shadow());
        ui_round(g,left,top,w,h,t->radius,t->bg);
        shell_heading(g,left+16,top+12,w-112,T18("Plugins   Ctrl+Alt+P","插件   Ctrl+Alt+P"),18,t->ink);
        ui_round(g,left+w-88,top+4,80,44,t->radius,t->surface);
        shell_button(g,left+w-88,top+15,80,T18("Close","关闭"),15,t->ink);
        char info[104],caps[128];
        if(p) {
            const char *state=p->fault ? T18("Fault","故障"):
                p->enabled ? T18("Enabled","已启用"):T18("Disabled","已停用");
            snprintf(info,sizeof(info),"%s   v%d   %s   %s",p->id,p->version,state,p->label);
            snprintf(caps,sizeof(caps),"%s%s%s%s%s%s%s",
                p->permissions&PL_CLOCK ? T18("Clock   ","时钟   "):"",
                p->permissions&PL_BATTERY ? T18("Battery   ","电池   "):"",
                p->permissions&PL_APP ? p->alias:"",
                p->permissions&PL_APP ? " > ":"",
                p->permissions&PL_APP ? p->app:"",
                p->permissions&PL_THEME ? "   ":"",
                p->permissions&PL_THEME ? p->accent:"");
        } else {
            strcpy(info,T18("No plugin installed","未安装插件"));
            strcpy(caps,T18("Install the clock demo or import a package","安装时钟示例或导入插件包"));
        }
        shell_heading(g,left+16,top+54,w-32,info,16,t->ink);
        shell_body(g,left+16,top+80,w-32,caps,15,t->muted);
        shell_body(g,left+16,top+106,w-32,T18("Import / export   ~/Plugins.json","导入与导出   ~/Plugins.json"),15,t->muted);
        const char *status=theme_result<0 ? T18("Theme unavailable","主题不可用"):
            theme_result ? (plugin_theme_active()?T18("Theme on","已应用主题"):T18("Theme off","撤销主题")):plugins_status();
        shell_body(g,left+16,top+134,w-32,status,16,t->ink);
    } else if(x<left || x>=left+w || y<top || y>=top+h ||
        (x>=left+w-88 && y<top+48)) {
        tool=0;
        return;
    }
    const char *labels[]={
        T18("1  Install","1  安装"),T18("2  Update","2  更新"),T18("3  Enable","3  启用"),
        T18("4  Disable","4  停用"),T18("5  Uninstall","5  卸载"),T18("6  Import","6  导入"),
        T18("7  Export","7  导出"),T18("8  Restore","8  恢复"),
        plugin_theme_active()?T18("9  Undo theme","9  撤销主题"):T18("9  Apply theme","9  应用主题")};
    for(int i=0;i<9;i++) {
        int bw=(w-16)/3,bx=left+8+(i%3)*bw,by=top+168+(i/3)*row;
        if(g) {
            int primary=(!p && !i) || (p && !p->enabled && i==2);
            ui_round(g,bx+3,by+2,bw-6,row-4,t->radius,primary?t->accent:t->surface);
            shell_button(g,bx+3,by+row/2-10,bw-6,labels[i],bw<142 ? 13:15,primary?t->on_accent:t->ink);
        } else if(x>=bx && x<bx+bw && y>=by && y<by+row) {
            plugin_command(i+1);
            return;
        }
    }
}

/* Geometry is shared by painting and hit testing. */
static void session_command(int op) {
    if(shell_blocked() || tool!=TOOL_SESSION || restoring) return;
    int ok=op==1 ? resume_save():op==2 ? recovery_write(resume_file,NULL,0):
           op==3 ? recovery_write(safe_file,"1\n",2):recovery_write(safe_file,NULL,0);
    session_result=ok ? op:-1;
    redraw=1;
    klog("P20_SESSION op=%d ok=%d\n",op,ok);
}

static void session_panel(graph_t *g,int x,int y) {
    const ew_theme_t *t=theme_current();
    int w=ui_width()>544 ? 520:ui_width()-24,h=278;
    int left=(ui_width()-w)/2,top=(ui_height()-h)/2;
    const char *states[]={T18("Save up to 6 apps. No documents or commands.","最多保存六个应用，不保存文档和命令"),
        T18("Saved for future sessions","已保存到后续会话"),
        T18("Saved session cleared","已清除保存的会话"),
        T18("Next session only: native safe mode","下次会话将使用原生安全模式"),
        T18("Safe mode cancelled","已取消安全模式")};
    if(g) {
        ui_round(g,left,top,w,h,t->radius,t->bg);
        shell_heading(g,left+16,top+16,w-114,T18("Session   Ctrl+Alt+Y","会话   Ctrl+Alt+Y"),18,t->ink);
        ui_round(g,left+w-90,top+6,80,44,t->radius,t->surface);
        shell_button(g,left+w-90,top+18,80,T18("Close","关闭"),15,t->ink);
        shell_body(g,left+16,top+66,w-32,restoring ? T18("Restoring…","正在恢复"):
            session_result<0 ? T18("Write failed","写入失败"):states[session_result],16,t->ink);
        shell_body(g,left+16,top+98,w-32,T18("Changes apply at the next login.","更改将在下次登录时生效。"),15,t->muted);
    } else if(x<left || x>=left+w || y<top || y>=top+h || (x>=left+w-90 && y<top+50)) {
        tool=0;
        return;
    }
    const char *labels[]={T18("1  Save session","1  保存会话"),T18("2  Forget","2  清除"),
                          T18("3  Safe once","3  安全模式"),T18("4  Cancel safe","4  取消安全模式")};
    for(int i=0;i<4;i++) {
        int bw=(w-16)/2,bx=left+8+(i%2)*bw,by=top+136+(i/2)*62;
        if(g) {
            ui_round(g,bx+3,by,bw-6,56,t->radius,t->surface);
            shell_button(g,bx+3,by+17,bw-6,labels[i],15,t->ink);
        } else if(x>=bx && x<bx+bw && y>=by && y<by+56) { session_command(i+1); return; }
    }
}

static void tools_panel(graph_t *g,int x,int y) {
    if(tool==TOOL_SESSION) { session_panel(g,x,y); return; }
    if(tool==TOOL_PLUGINS) { plugin_panel(g,x,y); return; }
    const ew_theme_t *t=theme_current();
    int w=ui_width()>584 ? 560:ui_width()-24;
    int row=(ui_height()-112)/5;
    if(row>60) row=60;
    int rows=tool==TOOL_MENU ? 3:5;
    int cols=tool==TOOL_MENU ? 3:4;
    int left=(ui_width()-w)/2,top=(ui_height()-rows*row-96)/2;
    const char *title=tool==TOOL_MENU ? T18("Tools","工具"):tool==TOOL_CALC ?
        T18("Quick calculation","快速计算"):T18("Clipboard","剪贴板");
    const char *line="Ctrl+Alt+U     1-9       Alt+V";
    if(tool==TOOL_CLIPS) line=text_store.paused ? T18("Paused","已暂停记录"):
        T18("Tap to copy   ·   Session only","轻点复制   ·   仅当前会话");
    if(tool==TOOL_CALC) line=solved<0 ? T18("Invalid or out of range","算式无效或超限"):
        solved ? answer:*formula ? formula:"0";
    if(g) {
        ui_round(g,left,top+5,w,rows*row+96,t->radius,chrome_shadow());
        ui_round(g,left,top,w,rows*row+96,t->radius,t->bg);
        shell_heading(g,left+16,top+12,w-108,title,18,t->ink);
        shell_body(g,left+16,top+53,w-26,line,16,t->muted);
        ui_round(g,left+w-86,top+4,78,44,t->radius,t->surface);
        shell_button(g,left+w-86,top+16,78,T18("Close","关闭"),15,t->ink);
    } else if(x<left || x>=left+w || y<top || y>=top+rows*row+96 ||
              (x>=left+w-86 && y<top+48)) {
        tool=0;
        return;
    }
    const char *labels[]={T18("1  Screen","1  全屏"),T18("2  Region","2  区域"),T18("3  Window","3  窗口"),
        T18("4  Color","4  取色"),T18("5  Rec test","5  录屏评估"),T18("6  Clipboard","6  剪贴板"),
        T18("7  Calculate","7  计算"),T18("8  Find / Recent","8  搜索与最近"),T18("9  Notices","9  通知历史")};
    const char *history[]={text_store.paused ? T18("Resume","继续"):T18("Pause","暂停"),
        T18("Clear all","清空"),clip_page ? T18("Newer","上一页"):T18("Older","下一页")};
    const char *keys="789/456*123-0.<+X=C";
    for(int i=0;i<rows;i++) {
        int count=tool==TOOL_CLIPS ? (i<4 ? 1:3):cols;
        for(int j=0;j<count;j++) {
            int k=i*cols+j,bx=left+6+j*(w-12)/count,by=top+82+row*i,bw=(w-12)/count;
            char key[2]={0};
            const char *name;
            if(tool==TOOL_MENU) name=labels[k];
            else if(tool==TOOL_CALC) {
                if(k==19) break;
                key[0]=keys[k];
                name=*key=='X' ? T18("Clear","清除"):*key=='<' ? "DEL":*key=='C' ? T18("Copy","复制"):key;
                if(k==18) bw*=2;
            } else if(i==4) name=history[j];
            else {
                int pos=i+clip_page*4;
                if(pos>=text_store.count && (pos || text_store.count)) break;
                name=text_store.count ? text_store.items[pos]:T18("No history","暂无记录");
            }
            if(g) {
                int primary=tool==TOOL_CALC && k==17;
                ui_round(g,bx+3,by+2,bw-6,row-4,t->radius,primary ? t->accent:t->surface);
                if(tool==TOOL_CLIPS && i<4) shell_body(g,bx+12,by+row/2-10,bw-24,name,16,t->ink);
                else shell_button(g,bx+4,by+row/2-10,bw-8,name,bw<142 ? 13:15,primary ? t->on_accent:t->ink);
            } else if(x>=bx && x<bx+bw && y>=by && y<by+row) {
                if(tool==TOOL_MENU) tool_choose(k+1);
                else if(tool==TOOL_CALC) calculate(*key);
                else history_choose(i+j);
                return;
            }
        }
    }
}

static int tools_key(unsigned code,unsigned mods) {
    if(!p17_enabled() || shell_blocked()) return 0;
    if(!tool) {
        if(mods==12 && code==22) tools_show(TOOL_MENU);
        else if(mods==8 && code==47) tools_show(TOOL_CLIPS);
        else return 0;
        return 1;
    }
    if(code==42 || code==54 || code==29 || code==97 || code==56 || code==100 ||
       code==125 || code==126) return 0;
    if(code==1) { tool=0; redraw=1; }
    else if(tool==TOOL_SESSION && code>=2 && code<=5) session_command(code-1);
    else if(tool==TOOL_PLUGINS && code>=2 && code<=10) plugin_command(code-1);
    else if(tool==TOOL_MENU && code>=2 && code<=10) tool_choose(code-1);
    else if(tool==TOOL_CLIPS) {
        if(code>=2 && code<=5) history_choose(code-2);
        if(code==25 || code==46 || code==15) history_choose(code==25 ? 4:code==46 ? 5:6);
    } else if(tool==TOOL_CALC) {
        if(code>=2 && code<=11) calculate(code==9 && (mods&1) ? '*':"1234567890"[code-2]);
        else if(code==13) calculate(mods&1 ? '+':'=');
        else if(code==28 || code==96) calculate('=');
        else if(code==46) calculate(mods&4 ? 'C':'X');
        else if(code==12 || code==14 || code==52 || code==53)
            calculate(code==12 ? '-':code==14 ? '<':code==52 ? '.':'/');
    }
    return 1;
}
#undef T18
