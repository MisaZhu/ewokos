/* Trusted, seat-only tools. No clipboard contents or capture commands
 * cross the resident protocol or desktop command interface. */
#include "productivity.h"
#include "capture.h"
#include "tool-grid.h"
#define T18(en,zh) (resident_chinese ? (zh):(en))
static int theme_result,session_result;
static int clip_page,cursor_item,hover_item;
static int saved_count,safe_pending;
static const char calc_keys[]="789/456*123-0.<+X=C";

/* Summarize the files only at open or write time. Do not call resume_load
 * here: it would start programs merely from looking at the panel. */
static void session_status(void) {
    char flag[2];
    resume_set_t s;
    safe_pending=recovery_read(safe_file,flag,2) && !memcmp(flag,"1\n",2);
    saved_count=recovery_read(resume_file,&s,sizeof(s)) && !memcmp(s.magic,"ERS1",4)
        && s.count<=RESUME_LIMIT ? s.count:-1;
}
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
    cursor_item=hover_item=GRID_BLANK;
    tool=page;
    redraw=1;
    if(page==TOOL_SESSION) {
        session_result=0;
        session_status();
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

/* Called only for a validated local launcher selection. Never execute an
 * operation from the resident process: the next input must come from the seat. */
static int tools_open_panel(int page) {
    if(shell_blocked() || !p17_enabled() || page<TOOL_MENU || page>TOOL_SESSION) return 0;
    tools_show(page);
    return 1;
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

static void session_command(int op) {
    if(shell_blocked() || tool!=TOOL_SESSION || restoring || op<1 || op>4) return;
    int ok=op==1 ? resume_save():op==2 ? recovery_write(resume_file,NULL,0):
           op==3 ? recovery_write(safe_file,"1\n",2):recovery_write(safe_file,NULL,0);
    session_result=ok ? op:-1;
    session_status();
    redraw=1;
    klog("P20_SESSION op=%d ok=%d\n",op,ok);
}

static unsigned tools_choices(tool_grid_t m) {
    if(tool==TOOL_SESSION && restoring) return 0;
    if(tool!=TOOL_CLIPS) return (1u<<m.count)-1;
    unsigned mask=1u<<4;
    if(text_store.count || text_store.current[0]) mask|=1u<<5;
    if(text_store.count>4) mask|=1u<<6;
    for(int i=0;i<4;i++) if(i+clip_page*4<text_store.count) mask|=1u<<i;
    return mask;
}

static void tools_invoke(int item) {
    if(shell_blocked() || item<0) return;
    if(tool==TOOL_SESSION) session_command(item+1);
    else if(tool==TOOL_PLUGINS) plugin_command(item+1);
    else if(tool==TOOL_MENU) tool_choose(item+1);
    else if(tool==TOOL_CALC) calculate(calc_keys[item]);
    else if(tool==TOOL_CLIPS) history_choose(item);
}

static void tools_pointer(int x,int y,int down) {
    if(shell_blocked()) return;
    tool_grid_t m=tool_grid(ui_width(),ui_height(),tool);
    int hit=tool_hit(m,x,y);
    if(hit>=0 && !(tools_choices(m)&(1u<<hit))) hit=GRID_BLANK;
    if(hit!=hover_item) {
        hover_item=hit;
        redraw=1;
    }
    if(!down || hit==GRID_BLANK) return;
    cursor_item=GRID_BLANK;
    if(hit==GRID_CLOSE || hit==GRID_OUT) {
        tool=0;
        klog("P24_PANEL dismissed\n");
    } else tools_invoke(hit);
    redraw=1;
}

static void plugin_summary(graph_t *g,tool_grid_t m) {
    const ew_theme_t *t=theme_current();
    const plugin_t *p=plugins_get();
    char info[112],caps[128];
    int x=m.panel.x+18,y=m.panel.y+54,w=m.panel.w-36;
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
    const char *status=theme_result<0 ? T18("Theme unavailable","主题不可用"):
        theme_result ? (plugin_theme_active()?T18("Theme on","已应用主题"):T18("Theme off","撤销主题")):plugins_status();
    int pitch=(m.body-54)/4;
    if(pitch<20) pitch=20;
    shell_heading(g,x,y,w,info,16,t->ink);
    shell_body(g,x,y+pitch,w,caps,14,t->muted);
    if(m.body>=136) shell_body(g,x,y+2*pitch,w,T18("Import / export   ~/Plugins.json","导入与导出   ~/Plugins.json"),14,t->muted);
    shell_body(g,x,y+(m.body>=136 ? 3:2)*pitch,w,status,15,t->ink);
}

static void session_summary(graph_t *g,tool_grid_t m) {
    const ew_theme_t *t=theme_current();
    const char *states[]={T18("Save up to 6 apps. No documents or commands.","最多保存六个应用，不保存文档和命令"),
        T18("Saved for future logins","已保存到后续会话"),
        T18("Saved session cleared","已清除保存的会话"),
        T18("Safe mode for the next login only","下次会话将使用原生安全模式"),
        T18("Safe mode cancelled","已取消安全模式")};
    int x=m.panel.x+18,y=m.panel.y,w=m.panel.w-36;
    shell_body(g,x,y+56,w,restoring ? T18("Restoring…","正在恢复"):
        session_result<0 ? T18("Write failed","写入失败"):states[session_result],15,t->ink);
    char summary[112];
    snprintf(summary,sizeof(summary),T18("Saved apps   %d       Next login   %s","已保存应用   %d       下次登录   %s"),
        saved_count<0 ? 0:saved_count,safe_pending ? T18("Safe mode","安全模式"):T18("Normal","正常"));
    shell_body(g,x,y+92,w,summary,15,t->muted);
}

static void tools_panel(graph_t *g) {
    const ew_theme_t *t=theme_current();
    tool_grid_t m=tool_grid(ui_width(),ui_height(),tool);
    tool_rect_t p=m.panel,close=tool_rect(m,GRID_CLOSE);
    unsigned choices=tools_choices(m);
    const char *title=tool==TOOL_MENU ? T18("Tools","工具"):tool==TOOL_CALC ?
        T18("Quick calculation","快速计算"):tool==TOOL_SESSION ? T18("Session","会话"):
        tool==TOOL_PLUGINS ? T18("Plugins","插件"):T18("Clipboard","剪贴板");
    const char *chord=tool==TOOL_MENU ? "Ctrl+Alt+U":tool==TOOL_CLIPS ? "Alt+V":
        tool==TOOL_SESSION ? "Ctrl+Alt+Y":tool==TOOL_PLUGINS ? "Ctrl+Alt+P":"Ctrl+C";
    panel_frame(g,p.x,p.y,p.w,p.h);
    shell_heading(g,p.x+18,p.y+14,p.w-114,title,19,t->ink);
    if(p.w>436) shell_body(g,p.x+p.w-210,p.y+16,116,chord,14,t->muted);
    panel_action(g,close.x,close.y,close.w,T18("Close","关闭"),hover_item==GRID_CLOSE);
    if(tool==TOOL_PLUGINS) plugin_summary(g,m);
    else if(tool==TOOL_SESSION) session_summary(g,m);
    else {
        const char *line=T18("Choose a tool    ·    1–9 or arrows + Enter","选择工具    ·    数字 1–9 或方向键与回车");
        if(tool==TOOL_CLIPS) line=text_store.paused ? T18("History paused","已暂停记录"):
            T18("Select to copy    ·    This session only","轻点复制    ·    仅当前会话");
        if(tool==TOOL_CALC) line=solved<0 ? T18("Invalid or out of range","算式无效或超限"):
            solved ? answer:*formula ? formula:"0";
        shell_body(g,p.x+18,p.y+52,p.w-36,line,tool==TOOL_CALC ? 18:14,tool==TOOL_CALC ? t->ink:t->muted);
    }
    const char *labels[]={T18("Screen","全屏"),T18("Region","区域"),T18("Window","窗口"),
        T18("Pick color","取色"),T18("Rec test","录屏评估"),T18("Clipboard","剪贴板"),
        T18("Calculate","计算"),T18("Files","文件搜索"),T18("Notices","通知历史")};
    const char *plugins[]={T18("Install","安装"),T18("Update","更新"),T18("Enable","启用"),
        T18("Disable","停用"),T18("Uninstall","卸载"),T18("Import","导入"),T18("Export","导出"),
        T18("Restore","恢复"),plugin_theme_active()?T18("Undo theme","撤销主题"):T18("Apply theme","应用主题")};
    const char *sessions[]={T18("Save session","保存会话"),T18("Forget","清除"),
        T18("Safe once","安全模式"),T18("Cancel safe","取消安全模式")};
    const char *history[]={text_store.paused ? T18("Resume","继续"):T18("Pause","暂停"),
        T18("Clear all","清空"),clip_page ? T18("Newer","上一页"):T18("Older","下一页")};
    for(int i=0;i<m.count;i++) {
        tool_rect_t r=tool_rect(m,i);
        int enabled=(choices&(1u<<i))!=0,selected=enabled && i==cursor_item;
        int filled=selected || (tool==TOOL_CALC && i==17);
        int over=i==hover_item && enabled;
        word fg=filled?t->on_accent:enabled?t->ink:t->muted;
        int cy=r.y+r.h/2,compact=r.w<142;
        const char *label;
        char key[2]={0};
        if(tool==TOOL_PLUGINS) label=plugins[i];
        else if(tool==TOOL_SESSION) label=sessions[i];
        else if(tool==TOOL_MENU) label=labels[i];
        else if(tool==TOOL_CALC) {
            key[0]=calc_keys[i];
            label=*key=='X' ? T18("Clear","清除"):*key=='<' ? "DEL":*key=='C' ? T18("Copy","复制"):key;
        } else if(i>=4) label=history[i-4];
        else if(enabled) label=text_store.items[i+clip_page*4];
        else {
            if(!text_store.count && !i) shell_button(g,r.x,r.y+12,r.w,T18("No history","暂无记录"),15,t->muted);
            continue;
        }
        if(over || selected) ui_round(g,r.x+1,r.y+1,r.w-2,r.h-2,t->radius,t->focus);
        ui_round(g,r.x+3,r.y+3,r.w-6,r.h-6,t->radius,filled ? t->accent:enabled?t->surface:t->bg);
        if(tool==TOOL_CALC || (tool==TOOL_CLIPS && i>=4)) {
            shell_button(g,r.x+4,cy-10,r.w-8,label,compact?14:16,fg);
        } else {
            key[0]='1'+i;
            if(r.w<144) shell_button(g,r.x+5,cy-10,r.w-10,label,r.w<114 ? 12:14,fg);
            else {
                ui_round(g,r.x+12,cy-12,24,24,6,filled?t->on_accent:t->bg);
                shell_button(g,r.x+12,cy-9,24,key,14,filled?t->accent:t->ink);
                shell_body(g,r.x+46,cy-10,r.w-54,label,15,fg);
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
    hover_item=GRID_BLANK;
    redraw=1;
    tool_grid_t m=tool_grid(ui_width(),ui_height(),tool);
    unsigned mask=tools_choices(m);
    if(code==1) { tool=0; klog("P24_PANEL dismissed\n"); }
    else if(code==103 || code==108 || code==105 || code==106 || code==102 || code==107 ||
            (code==15 && tool!=TOOL_CLIPS)) {
        int step=m.history ? 1:m.cols;
        int delta=code==103 ? -step:code==108 ? step:code==105 || (code==15 && (mods&1)) || code==107 ? -1:1;
        if(code==102 || code==107) cursor_item=GRID_BLANK;
        cursor_item=tool_step(m,cursor_item,delta,mask);
    } else if(code==28 || code==96 || code==57) {
        if(cursor_item>=0 && (mask&(1u<<cursor_item))) tools_invoke(cursor_item);
        else if(tool==TOOL_CALC) calculate('=');
    } else {
        cursor_item=GRID_BLANK;
        if((tool==TOOL_MENU || tool==TOOL_PLUGINS || tool==TOOL_SESSION) &&
            code>=2 && code<2u+(unsigned)m.count) tools_invoke(code-2);
        else if(tool==TOOL_CLIPS) {
            if(code>=2 && code<=5) history_choose(code-2);
            if(code==25 || code==46 || code==15) history_choose(code==25 ? 4:code==46 ? 5:6);
        } else if(tool==TOOL_CALC) {
            if(code>=2 && code<=11) calculate(code==9 && (mods&1) ? '*':"1234567890"[code-2]);
            else if(code==13) calculate(mods&1 ? '+':'=');
            else if(code==46) calculate(mods&4 ? 'C':'X');
            else if(code==12 || code==14 || code==52 || code==53)
                calculate(code==12 ? '-':code==14 ? '<':code==52 ? '.':'/');
        }
    }
    return 1;
}
#undef T18
