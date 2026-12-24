// NSH panel backend. Snapshot in, immutable JSX frame out. The compositor
// resolves all app/window ids, clips icons and owns the input dispatch.
const floor=Math.floor, min=Math.min, max=Math.max;
const mod=(n,d)=>((n%d)+d)%d;
const has=(mask,id)=>!!(mask&(1<<(id-1)));
let navy,blue,white,ice,barInk,barCard,classic;
const light={paper:0xfff6f8fc,ink:0xff172841,muted:0xff50637c,card:0xffe4ebf5,line:0xffc6d4e6,accent:0xff1d58ac};
const night={paper:0xff192b40,ink:0xfff1f6ff,muted:0xffb1c6dd,card:0xff293f59,line:0xff45617d,accent:0xff87bdff};
let s,c,W,H,layer;
const tr=(en,zh)=>s.language?zh:en;
const title=a=>tr(a.english,a.chinese);
const modes=['Floating','Tile','Scroll','Smart'];
const names=['浮动','平铺','滚动','智能'];
function mount(element) {
  if(!element)return;
  if(Array.isArray(element)) { for(const e of element)mount(e); return; }
  mount(element.type(element.props));
}
function draw(kind,x,y,w,h,color=0,size=0,op=0,arg=0,text='') {
  x=floor(x);y=floor(y);w=min(W-x,floor(w));h=min(H-y,floor(h));
  if(x<0||y<0||w<=0||h<=0)return;
  emit(layer,kind,x,y,w,h,color,size,op,arg,String(text));
}
function box(x,y,w,h,color,r=0) {
  if(s.theme && r>=6)r=floor(r*s.theme.radius/9);
  draw(RD_RECT,x,y,w,h,color,min(r,floor(w/2),floor(h/2)));
}
function label(x,y,w,h,text,color=c.ink,size=16,center=false) {
  if(text)draw(RD_TEXT,x,y+(h-size-4)/2,w,size+4,color,size,+center,0,text);
}
const hit=(x,y,w,h,op,arg=0,selected=false)=>draw(RD_HIT,x,y,w,h,0,+selected,op,arg);
const icon=(x,y,size,app)=>draw(RD_ICON,x,y,size,size,0,0,0,app);
const preview=(x,y,w,h,id)=>draw(RD_PREVIEW,x,y,w,h,0,0,0,id);
function button(x,y,w,h,text,op,arg=0,active=false,selected=false) {
  const pad=s.theme?floor(s.theme.gap/4):2;
  box(x+pad,y+pad,w-2*pad,h-2*pad,active?blue:c.card,9);
  label(x+5,y,w-10,h,text,active?white:op?c.ink:c.muted,15,true);
  if(op)hit(x,y,w,h,op,arg,selected);
}
// Keep native slots when either half of the bar is in fallback. The full
// resident pair instead shares this geometry and compositor-owned hit map.
function unified() { return W>=352 && (s.modules&(RS_BAR|RS_SPACES))===(RS_BAR|RS_SPACES); }
function centerWidth() { return W>=1056?228:W>=790?152:W>=500?76:0; }
function TopBar() {
  if(!unified())return <MixedBar/>;
  const h=s.bar,cy=floor(h/2),cw=centerWidth(),cx=floor((W-cw)/2);
  box(0,0,W,h,navy);
  box(0,h-1,W,1,classic?barCard:c.line);
  // 0..44 is reserved for the native guide even when the shell is busy.
  icon(55,cy-12,24,0);
  hit(44,0,48,h,RA_OPEN,RS_LAUNCHER);
  const power=s.battery<0?'':(s.charging>0?'+':'')+s.battery+'%';
  const clock=s.clock||'--:--';
  const plugin=[s.plugin_clock?clock:'',s.plugin_battery?power:''].filter(Boolean).join(' ');
  if(cw) {
    const date=(s.date||'').replace(/^\d{4}-/,'').replace('-',' / ');
    const value=plugin?[cw>146?s.plugin_label:'',plugin].filter(Boolean).join('  '):
                [cw>146?date:'',clock].filter(Boolean).join('    ');
    label(cx,0,cw,h,value,barInk,cw>146?16:14,true);
    hit(cx,0,cw,h,RA_OPEN,RS_CONTROL);
  }
  const compact=W<660,keys=compact?44:88,ime=compact?44:64;
  const end=W-keys-ime, start=max(cw?cx+cw:180,end-(compact?54:254));
  if(end-start>=38) {
    const r=end-23;
    // Keep literal addresses in Control Center. This glyph describes
    // address assignment only. A link-local address is not Internet access.
    if(s.network && end-start>=100) {
      const col=s.network==='Offline'?(classic?ice:c.muted):barInk;
      const mid=r-53;
      box(mid-5,cy-8,10,7,col,2);
      box(mid-1,cy-1,2,4,col);
      box(mid-8,cy+2,16,2,col);
      box(mid-10,cy+3,6,5,col,1);
      box(mid+4,cy+3,6,5,col,1);
      if(s.network==='Offline')box(mid-3,cy-6,6,3,navy);
    }
    if(power && end-start>172)label(r-156,0,72,h,power,barInk,14,true);
    for(let i=0;i<2;i++){
      const y=cy-5+i*9;
      box(r-9,y,18,2,barInk);
      box(r-6+i*7,y-2,5,6,barInk,2);
    }
    if(s.unread&&s.keyboard>=0)box(r+8,cy-13,7,7,blue,3);
    hit(start,0,end-start,h,RA_OPEN,RS_CONTROL);
  }
  label(end,0,ime,h,s.ime?tr('PY','中'):'ABC',classic?ice:c.accent,14,true);
  hit(end,0,ime,h,RA_IME);
  const x=W-keys;
  if(s.keyboard===1)box(x+4,4,keys-8,h-8,blue,7);
  const ink=s.keyboard===1?white:barInk;
  if(s.keyboard<0) {
    // When no client accepts text, expose notification history rather
    // than a second launcher button.
    const mid=x+keys/2;
    box(mid-10,cy-8,20,16,ink,3);
    box(mid-8,cy-6,16,12,navy,1);
    box(mid-5,cy-3,10,2,ink);
    box(mid-5,cy+1,7,2,ink);
    if(s.unread)box(mid+7,cy-12,7,7,blue,3);
  } else if(!compact)label(x,0,keys,h,s.keyboard?tr('Hide','收起'):tr('Keyboard','键盘'),ink,14,true);
  else {
    box(x+11,cy-8,22,16,ink,3);
    box(x+13,cy-6,18,12,s.keyboard===1?blue:navy,2);
    for(let i=0;i<4;i++)box(x+15+i*4,cy-3,2,2,ink);
    box(x+17,cy+2,10,2,ink);
  }
  hit(x,0,keys,h,s.keyboard<0?RA_OPEN:RA_KEYBOARD,s.keyboard<0?RS_NOTICES:0);
}
function Workspaces() {
  if(!unified())return <MixedSpaces/>;
  const h=s.bar,cy=floor(h/2),cw=centerWidth(),edge=cw?floor((W-cw)/2):182;
  const mode=s.modes[s.workspace],wide=edge>=386,modeWidth=wide?106:44;
  const count=min(s.spaces.length,max(0,floor((edge-92-44-modeWidth)/44)));
  const start=max(0,min(s.workspace-floor(count/2),s.spaces.length-count));
  for(let i=start;i<start+count;i++) {
    const x=92+44*(i-start),active=i===s.workspace;
    if(active)box(x+6,cy-13,32,26,blue,7);
    else if(s.windows.some(win=>win.space===i+1))box(x+17,h-6,10,2,blue);
    label(x,0,44,h,String(i+1),active?white:barInk,15,true);
    hit(x,0,44,h,RA_SPACE,i+1);
  }
  const x=92+44*count;
  // Four panes for Overview. Draw strokes directly, independent of symbol fonts.
  const ink=s.overlay===RS_OVERVIEW?blue:barInk;
  for(let j=0;j<4;j++)box(x+13+(j%2)*10,cy-9+floor(j/2)*10,8,8,ink,2);
  hit(x,0,44,h,RA_OPEN,RS_OVERVIEW);
  label(x+44,0,modeWidth,h,wide?tr(modes[mode],names[mode])+'  ›':(s.workspace+1)+' ›',
        classic?ice:c.accent,14,true);
  hit(x+44,0,modeWidth,h,RA_OPEN,RS_SPACES);
}
function MixedBar() {
  const h=s.bar;
  box(0,0,W,h,navy);
  icon(12,(h-26)/2,26,0);
  if(W>=620)label(48,0,91,h,'EwokOS',barInk,18);
  if(W>=976)label(140,0,128,h,tr('Applications','应用'),ice,16,true);
  hit(0,0,W>=976?270:W>=620?146:48,h,RA_OPEN,RS_LAUNCHER);
  if(W>=752){
    label(270,0,108,h,tr('Overview','总览'),ice,16,true);
    hit(270,0,108,h,RA_OPEN,RS_OVERVIEW);
  }
  const x=W>=976?674:W>=752?474:W>=620?254:172,end=W>=590?W-248:W-120;
  const width=end-x-6;
  if(width>=42) {
    const power=s.battery<0?'':(s.charging>0?'+':'')+s.battery+'%';
    const clock=s.clock||'--:--';
    // A fixed, read-only slot. The system retains the control-center hit.
    const value=[s.plugin_clock?clock:'',s.plugin_battery?power:''].filter(Boolean).join(' ');
    const text=value ? [width>146?s.plugin_label:'',value].filter(Boolean).join('  '):
      [width>340?s.network:'',width>158?power:'',clock].filter(Boolean).join('    ');
    box(x,4,width,h-8,s.overlay===RS_CONTROL?blue:barCard,9);
    label(x+7,0,width-(width>110?40:14),h,text,s.overlay===RS_CONTROL?white:barInk,15,true);
    if(width>110){
      for(let j=0;j<2;j++) {
        box(x+width-28,h/2-5+j*9,17,2,s.overlay===RS_CONTROL?white:ice);
        box(x+width-25+j*7,h/2-7+j*9,4,6,s.overlay===RS_CONTROL?white:ice);
      }
    }
    if(s.unread)box(x+width-11,5,9,9,0xffffae59,4);
    hit(x,0,width,h,RA_OPEN,RS_CONTROL);
  }
  if(W>=590){
    label(W-248,0,112,h,s.ime?tr('Pinyin','拼音'):'ABC',classic?0xff7ce3db:c.accent,16,true);
    hit(W-248,0,112,h,RA_IME);
  }
  const right=W>=590?132:116;
  box(W-right,4,right-8,h-8,s.keyboard===1?blue:barCard,9);
  label(W-right+4,0,right-16,h,s.keyboard<0?tr('Search','搜索'):
        s.keyboard?tr('Hide keys','收起键盘'):tr('Keyboard','键盘'),s.keyboard===1?white:barInk,15,true);
  hit(W-right,0,right-8,h,s.keyboard<0?RA_OPEN:RA_KEYBOARD,s.keyboard<0?RS_LAUNCHER:0);
}
function MixedSpaces() {
  const h=s.bar;
  if(W>=752)for(let i=0;i<min(s.spaces.length,W>=976?4:2);i++){
    const x=378+46*i;
    box(x+2,5,40,h-10,i===s.workspace?blue:barCard,8);
    label(x,0,44,h,String(i+1),i===s.workspace?white:barInk,16,true);
    hit(x,0,46,h,RA_SPACE,i+1);
  }
  const x=W>=976?566:W>=620?146:48,w=W>=620?104:74;
  box(x,4,w,h-8,barCard,9);
  const mode=s.modes[s.workspace];
  label(x+3,0,w-6,h,(s.workspace+1)+' '+(W<620?'WM':tr(modes[mode],names[mode])),barInk,15,true);
  hit(x,0,w,h,RA_OPEN,RS_SPACES);
}
function Dock() {
  const list=s.icons.filter(id=>id>0);
  if(!list.length)return;
  const tablet=s.dock===100,size=tablet?52:42,cell=tablet?82:70;
  let cap=max(1,floor((W-32)/cell));
  if(list.length>cap)cap=max(1,floor((W-128)/cell));
  const pages=Math.ceil(list.length/cap),start=mod(s.dock_page,pages)*cap;
  const visible=list.slice(start,start+cap),left=floor((W-visible.length*cell)/2);
  const extra=pages>1?56:10,base=H-(tablet?56:50),half=cell/2-1;
  const x0=left-extra,width=visible.length*cell+2*extra;
  box(x0,base-half,width,half*2,c.line,16);
  box(x0+1,base-half+1,width-2,half*2-2,c.paper,15);
  if(pages>1) {
    button(left-48,base-24,44,48,'‹',RA_PAGE,-1);
    button(W-left+4,base-24,44,48,'›',RA_PAGE,1);
  }
  visible.forEach((id,i)=>{
    const x=left+cell/2+i*cell;
    if(s.focused===id)box(x-cell/2+4,base-half+4,cell-8,half*2-8,c.card,12);
    icon(x-size/2,base-size/2-2,size,id);
    if(has(s.running|s.starting,id)) {
      const w=s.focused===id?20:8;
      box(x-w/2,base+half-9,w,3,has(s.starting,id)?c.muted:c.accent,1);
    }
    if(s.instances[id-1]>1) {
      box(x+10,base-30,22,22,blue,11);
      label(x+10,base-30,22,22,String(s.instances[id-1]),white,13,true);
    }
    hit(x-cell/2,base-half,cell,half*2,RA_LAUNCH,id);
  });
}
const aliases={
  notes:'note memo text bianjian biji 便签 笔记',calc:'math jsq jisuan',counter:'nsh +1 jishu',
  gallery:'ui demo zujian',palette:'color tiaose',gomoku:'game wuziqi',activity:'process monitor top 进程',
  files:'file home wenjian 文档',terminal:'term command console cmd shell zhongduan 命令行',
  editor:'edit text bianji',settings:'preferences shezhi',network:'wifi wi-fi wlan network 网络 无线 wangluo',
  images:'photo viewer tupian',media:'video music yinyue 视频 音乐',browser:'web www liulan'
};
function results() {
  const rows=[];
  function add(op,arg,en,zh,keys='',app=null) {
    rows.push({op,arg,label:tr(en,zh),match:(en+' '+zh+' '+keys).toLowerCase(),app});
  }
  const query=s.query.trim().toLowerCase(),recent=s.recent||[];
  const visible=apps.filter(a=>a.name!=='desktop'&&has(s.available,a.id));
  const order=id=>recent.includes(id)?recent.indexOf(id):100+id;
  if(!query || ['最近','recent','zuijin'].includes(query))visible.sort((a,b)=>order(a.id)-order(b.id));
  for(const a of visible) {
    const used=recent.includes(a.id);
    add(RA_LAUNCH,a.id,a.english,a.chinese,a.name+' '+(aliases[a.name]||'')+
      (used?' recent 最近 zuijin':''),a);
  }
  const target=apps.find(a=>a.id===s.plugin_app);
  if(target && s.plugin_alias && has(s.available,target.id)) {
    const text=s.plugin_alias+' · '+title(target);
    add(RA_PLUGIN,target.id,text,text,'plugin 插件',target);
  }
  add(RA_FONT,0,'Display and fonts','显示与字体','font dpi size ziti 字号 缩放');
  add(RA_OPEN,RS_OVERVIEW,'Overview','窗口总览','switch overview 切换');
  add(RA_OPEN,RS_CONTROL,'Control center','控制中心','panel kongzhi shengyin sound volume brightness 音量 声音 亮度');
  add(RA_OPEN,RS_NOTICES,'Notifications','通知中心','history tongzhi');
  add(RA_THEME,!s.dark?1:0,s.dark?'Light theme':'Dark theme',s.dark?'浅色主题':'深色主题','appearance theme zhuti');
  if(s.profile>=0) {
    add(RA_TOOL,1,'Tools','工具','gongju screenshot capture 截图');
    add(RA_TOOL,2,'Clipboard history','剪贴板历史','jiantieban paste');
    add(RA_TOOL,3,'Quick calculation','快速计算','math expression');
    add(RA_TOOL,4,'Manage plugins','插件管理','chajian extensions');
    add(RA_TOOL,5,'Session and recovery','会话与恢复','huihua restore safe');
    add(RA_PROFILE,0,'Hybrid mode','混合模式','hunhe');
    add(RA_PROFILE,1,'Desktop mode','桌面模式','zhuomian');
    add(RA_PROFILE,2,'Tablet mode','平板模式','pingban');
  }
  ['Light','Endor Classic','Dark','High contrast','Ewok Endor','Tokyo Night','Catppuccin Mocha','Gruvbox','Nord']
    .forEach((name,id)=>add(RA_PRESET,id,'Theme · '+name,'主题 · '+name,
                            'zhuti '+['浅色','经典','深色','高对比','forest 森林','tokyo','mocha','gruvbox','nord'][id]));
  for(const a of apps)if(a.name!=='desktop'&&has(s.available,a.id)) {
    if(a.multiple)add(RA_NEW,a.id,'New '+a.english,'新建'+a.chinese,'new window');
    const pin=has(s.pinned,a.id);
    add(pin?RA_UNPIN:RA_PIN,a.id,(pin?'Unpin ':'Pin ')+a.english,(pin?'取消固定':'固定')+a.chinese,'dock');
  }
  for(const win of s.windows)
    add(RA_PICK,win.id,'Switch to '+win.title,'切换到 '+win.title,'window '+win.space);
  if(s.focused){
    add(RA_LEFT,0,'Tile left','左侧平铺','left zuo');
    add(RA_RIGHT,0,'Tile right','右侧平铺','right you');
    add(RA_FLOAT,0,'Toggle floating','切换浮动','float fudong');
    add(RA_MAX,0,'Maximize or restore','最大化或还原','maximize');
    add(RA_MIN,0,'Minimize','最小化','minimize');
    add(RA_CLOSE,0,'Close window','关闭窗口','close guanbi');
  }
  s.spaces.forEach((name,i)=>{
    add(RA_SPACE,i+1,'Workspace '+(i+1)+' '+name,'工作区 '+(i+1)+' '+name,'space');
    if(s.focused)add(RA_MOVE,i+1,'Move to workspace '+(i+1),'移动至工作区 '+(i+1),name);
  });
  modes.forEach((mode,i)=>add(RA_LAYOUT,i,mode+' layout',names[i]+'布局','layout'));
  add(RA_SLEEP,0,'Sleep','待机','sleep shuimian 睡眠');
  if(s.lock_available)add(RA_LOCK,0,'Lock screen','锁屏','lock suoping');
  const words=query.split(/\s+/);
  const found=rows.filter(r=>words.every(w=>r.match.includes(w)));
  if(query && s.answer)found.unshift({op:RA_ANSWER,arg:0,label:'=  '+s.answer});
  if(query && s.files)for(const f of s.files)
    found.push({op:RA_FILE,arg:f.id,label:f.name,recent:f.recent});
  return found;
}
function Keys({x,y,w}) {
  const numeric=s.search_keys===2;
  const lines=numeric?['1234567890','+-*/.=_',' ']:['qwertyuiop','asdfghjkl','zxcvbnm'];
  lines.forEach((row,i)=>{
    const cell=min(54,floor(w/10)),base=x+floor((w-row.length*cell)/2);
    if(numeric&&i===2)return;
    for(let j=0;j<row.length;j++)
      button(base+j*cell,y+46*i,cell,46,row[j],RA_SEARCH,row.charCodeAt(j));
  });
  const cell=min(54,floor(w/10)),base=x+floor((w-10*cell)/2);
  button(base,y+92,cell,46,numeric?'ABC':'123',RA_SEARCH,10);
  button(base+9*cell,y+92,cell,46,tr('Spc','空格'),RA_SEARCH,32);
  if(numeric) {
    button(base+cell,y+92,3*cell,46,s.ime?'拼音':'ABC',RA_SEARCH,11);
    button(base+4*cell,y+92,5*cell,46,tr('Clear','清空'),RA_SEARCH,0);
  }
}
function Launcher() {
  const width=min(610,W-16),x=floor((W-width)/2);
  const keys=s.search_keys&&H-s.bar>=308?138:0;
  const cap=min(8,max(1,floor((H-s.bar-126-keys)/52))),entries=results();
  const count=max(1,Math.ceil(entries.length/cap));
  const index=mod(mod(s.page,count)*cap+s.selected,max(1,entries.length)),p=floor(index/cap);
  const rows=entries.slice(p*cap,(p+1)*cap),selected=index%cap;
  // Do not move the search field or soft keys when a query filters the list.
  const pad=H-s.bar<316?64:72,full=pad+cap*52+54+keys;
  const y=s.bar+max(0,floor((H-s.bar-full)/2));
  const bottom=y+pad+(keys?cap:max(1,rows.length))*52;
  const frame=bottom-y+54+keys;
  box(x,y,width,frame,c.line,12);
  box(x+1,y+1,width-2,frame-2,c.paper,11);
  const compact=width<455;
  const field=width-(compact?162:217),hint=compact?tr('Search','搜索'):tr('Search apps, files and commands','搜索应用、文件和命令');
  label(x+20,y+8,24,48,'›',c.accent,24,true);
  label(x+48,y+8,field-40,48,s.query||hint,s.query?c.ink:c.muted,17);
  hit(x+8,y+8,field,48,RA_SEARCH,9);
  if(!compact)button(x+width-206,y+8,48,48,s.ime?'拼音':'EN',RA_SEARCH,11,!!s.ime);
  if(s.query)button(x+width-158,y+8,50,48,tr('Del','删除'),RA_SEARCH,8);
  button(x+width-108,y+8,50,48,'ABC',RA_SEARCH,9,!!s.search_keys);
  button(x+width-58,y+8,50,48,'×',RA_DISMISS);
  box(x+14,y+60,width-28,1,c.line);
  if(!rows.length)label(x+20,y+pad,width-40,48,tr('No matches','没有匹配的结果'),c.muted,16,true);
  rows.forEach(({op,arg,label:text,app,recent},i)=>{
    const a=i===selected,ry=y+pad+i*52;
    if(a)box(x+10,ry,width-20,50,c.card,7);
    if(a)box(x+10,ry+9,3,32,blue,1);
    if(app)icon(x+22,ry+10,30,app.id);
    else if(op===RA_FILE)icon(x+22,ry+10,30,apps.find(a=>a.name==='files').id);
    else label(x+18,ry,38,50,op===RA_PICK?'↗':'›',c.accent,22,true);
    const actions=app&&a&&op===RA_LAUNCH;
    const side=actions?(app.multiple?142:70):0;
    const hint=compact?'':op===RA_ANSWER?tr('Copy result','复制结果'):op===RA_FILE?
      (recent?tr('Recent file','最近文件'):tr('File','文件')):op===RA_PICK?tr('Window','窗口'):
      op===RA_PRESET?tr('Apply','应用'):op===RA_PLUGIN?tr('Plugin','插件'):
      app&&s.recent?.includes(arg)?tr('Recent','最近使用'):app&&app.name==='terminal'?'Alt + Enter':
      app&&app.name==='editor'?'Alt + E':'';
    label(x+66,ry,width-side-84-(hint?94:0),50,text,a?c.accent:c.ink,16);
    if(hint)label(x+width-side-112,ry,92,50,hint,c.muted,13,true);
    hit(x+10,ry,width-side-20,50,op,arg,a);
    if(actions) {
      if(app.multiple)button(x+width-152,ry+2,72,46,tr('New','新建'),RA_NEW,app.id);
      const pin=has(s.pinned,app.id);
      button(x+width-80,ry+2,68,46,pin?tr('Unpin','取消'):tr('Pin','固定'),pin?RA_UNPIN:RA_PIN,app.id);
    }
  });
  const info=count>1?(p+1)+' / '+count+'     ':'';
  const pinHint=!compact&&rows[selected]?.op===RA_LAUNCH?tr('   ·   Ctrl+P pin/unpin','   ·   Ctrl+P 切换固定'):'';
  label(x+74,bottom+1,width-148,48,info+(compact?tr('Enter','回车'):tr('Enter open   ·   Esc close','回车执行   ·   Esc 关闭'))+pinHint,c.muted,13,true);
  if(count>1) {
    button(x+12,bottom+1,54,48,'‹',RA_PAGE,-1);
    button(x+width-66,bottom+1,54,48,'›',RA_PAGE,1);
  }
  if(keys)return <Keys x={x+12} y={bottom+50} w={width-24}/>;
}

function Overview() {
  box(0,s.bar,W,H-s.bar,classic?0xff122138:navy);
  label(24,s.bar+6,W-152,48,tr('Open windows','打开的窗口')+'   '+s.windows.length,barInk,21);
  button(W-116,s.bar+6,100,48,tr('Close','关闭'),RA_DISMISS);
  const n=s.windows.length;
  const cols=min(4,max(1,floor((W-32)/235)),max(1,Math.ceil(Math.sqrt(n))));
  const top=s.bar+64,area=H-top-92;
  const possible=min(3,max(1,floor(area/120)));
  const rows=n<=possible*cols?max(1,Math.ceil(n/cols)):min(3,max(1,floor((area-48)/120)));
  const cap=cols*rows,pages=max(1,Math.ceil(n/cap));
  const index=mod(mod(s.page,pages)*cap+s.selected,max(1,n)),page=floor(index/cap);
  const list=s.windows.slice(page*cap,(page+1)*cap),selected=index%cap;
  const rh=floor((area-(pages>1?48:0))/rows);
  const cell=min(floor((W-32)/cols),floor(rh*1.62));
  if(!list.length)label(20,H/2-30,W-40,60,tr('No open windows','暂无窗口'),ice,17,true);
  list.forEach((win,i)=>{
    const row=floor(i/cols),inRow=min(cols,list.length-row*cols);
    const x=floor((W-inRow*cell)/2)+(i%cols)*cell+4,y=top+row*rh,w=cell-8,h=rh-8;
    const active=i===selected;
    box(x,y,w,h,active?blue:c.line,12);
    box(x+2,y+2,w-4,h-4,barCard,10);
    box(x+6,y+6,w-12,h-48,navy,8);
    preview(x+8,y+8,w-16,h-52,win.id);
    const text=win.title||(apps[win.app-1]?title(apps[win.app-1]):'Wayland');
    if(win.app)icon(x+10,y+h-34,26,win.app);
    label(x+44,y+h-42,w-56,40,win.space+'   '+text+(win.minimized?'  —':''),barInk);
    hit(x,y,w,h,RA_PICK,win.id,active);
  });
  if(pages>1){
    button(W/2-110,H-136,60,48,'‹',RA_PAGE,-1);
    label(W/2-50,H-136,100,48,(page+1)+' / '+pages,barInk,15,true);
    button(W/2+50,H-136,60,48,'›',RA_PAGE,1);
  }
  const step=min(144,floor((W-16)/s.spaces.length));
  s.spaces.forEach((name,i)=>{
    const x=(W-step*s.spaces.length)/2+i*step,y=H-78,active=i===s.workspace;
    box(x+2,y,step-4,70,active?blue:c.line,9);
    preview(x+7,y+5,step-14,38,-i-1);
    label(x+4,y+43,step-8,24,(i+1)+(step>=100?' '+name:''),active?white:c.ink,14,true);
    hit(x,y,step,70,RA_SPACE,i+1);
  });
}
// The first rectangle is also the compositor's inside/outside boundary.
// Profile changes preserve 44dp targets down to a 360dp high screen.
function panelArea() {
  const edge=W>=500?12:6,width=min(W-2*edge,420),compact=H<s.bar+464;
  const pad=compact?8:16,top=s.bar+(compact?4:10);
  return {left:W-width-edge,top,width,x:W-width-edge+pad,w:width-2*pad,compact};
}
function Panel(area,height,heading,trailing=0) {
  const {left,top,width,x,w}=area;
  box(left,top,width,height,c.line,15);
  box(left+1,top+1,width-2,height-2,c.paper,14);
  label(x+4,top+6,w-54-trailing,44,heading,c.ink,20);
  const close=x+w-44;
  label(close,top+6,44,44,'×',c.muted,22,true);
  hit(close,top+6,44,44,RA_DISMISS);
}
// Resolve selection *after* filtering capabilities. Enter and touch share
// one hit record. Device readings and disabled controls cannot take focus.
function panelActions() {
  const items=[];
  function add(x,y,w,h,op,arg,paint) {
    if(!op) {paint(false);return;}
    items.push({x,y,w,h,op,arg,paint});
  }
  function finish() {
    items.forEach(({x,y,w,h,op,arg,paint},i)=>{
      const active=i===mod(s.selected,items.length);
      paint(active);
      hit(x,y,w,h,op,arg,active);
    });
  }
  return {add,finish};
}
// Small, pixel-aligned strokes avoid dependence on an icon font.
function panelGlyph(name,x,y,ink,bg) {
  const rect=(a,b,w,h,r=0,col=ink)=>box(x+a,y+b,w,h,col,r);
  if(name==='theme'){
    rect(0,0,18,18,9);rect(2,2,14,14,7,bg);rect(9,2,3,14);rect(12,3,2,12);rect(14,5,2,8);
  } else if(name==='keys'){
    rect(0,2,19,14,3);rect(2,4,15,10,1,bg);
    for(let i=0;i<4;i++)rect(4+i*3,6,2,2);
    rect(5,10,9,2);
  } else if(name==='sound'){
    rect(1,6,4,6,1);rect(5,4,2,10);rect(7,2,2,14);rect(12,6,2,6,1);rect(16,3,2,12,1);
  } else if(name==='light'){
    rect(4,4,10,10,5);rect(6,6,6,6,3,bg);
    rect(8,0,2,3);rect(8,15,2,3);rect(0,8,3,2);rect(15,8,3,2);
  } else if(name==='inbox'){
    rect(0,1,18,16,3);rect(2,3,14,12,1,bg);rect(4,6,10,2);rect(4,10,6,2);
  } else if(name==='lock'){
    rect(3,0,12,12,5);rect(5,2,8,8,3,bg);rect(1,7,16,11,2);rect(8,10,2,5,1,bg);
  } else if(name==='settings'){
    rect(0,4,18,2);rect(4,2,4,6,1);rect(0,12,18,2);rect(10,10,4,6,1);
  } else if(name==='sleep'){
    rect(0,0,18,18,9);rect(6,-2,14,14,7,bg);
  }
}
function tile(actions,x,y,w,h,text,op,arg=0,glyph='',chosen=false) {
  actions.add(x,y,w,h,op,arg,active=>{
    const fg=chosen?white:op?c.ink:c.muted,bg=chosen?blue:c.card;
    if(active)box(x+1,y+1,w-2,h-2,c.accent,9);
    const inset=active?3:2;
    box(x+inset,y+inset,w-inset*2,h-inset*2,bg,8);
    if(active&&chosen)box(x+6,y+h-8,w-12,2,white);
    const mark=glyph && w>=108;
    if(mark)panelGlyph(glyph,x+13,y+floor(h/2)-9,chosen?fg:op?c.accent:c.muted,bg);
    label(x+(mark?34:4),y,w-(mark?42:8),h,text,fg,w<108?14:15,true);
  });
}
function Level(actions,x,y,w,h,kind,name,value,op) {
  const cy=y+floor(h/2),live=value>=0;
  panelGlyph(kind,x+8,cy-9,op?c.ink:c.muted,c.paper);
  label(x+34,y,94,h,name,c.ink,15);
  const end=x+w-(op?102:10);
  if(!live) {
    // A write-only backlight must not display a fabricated current level.
    const empty=op?tr('Set level','设置'):tr('Unavailable','不可用');
    label(end-78,y,78,h,empty,c.muted,14,true);
    if(op)tile(actions,x+w-96,y,96,h,'50%',op,50);
    return;
  }
  label(end-44,y,44,h,value+'%',c.muted,14,true);
  const span=end-x-170;
  if(span>12) {
    box(x+122,cy-2,span,4,c.line,2);
    box(x+122,cy-2,floor(span*value/100),4,op?blue:c.muted,2);
    if(op)box(x+118+floor(span*value/100),cy-4,8,8,blue,4);
  }
  if(op) {
    // Keep the keyboard sequence stable at both extremes. Repeated Enter
    // must not move on to the next control when a reading reaches 100%.
    tile(actions,x+w-96,y,48,h,'−',op,max(op===RA_BRIGHTNESS?3:0,value-10));
    tile(actions,x+w-48,y,48,h,'+',op,min(100,value+10));
  }
}
function Switches() {
  const area=panelArea(),{x,w,top,compact}=area;
  const half=floor(w/2),third=floor(w/3),profiles=s.profile>=0;
  const rows=profiles?6:5;
  const h=compact?min(56,floor((H-top-12)/rows)):52;
  const extra=compact?0:112;
  Panel(area,12+h*rows+extra,tr('Control center','控制中心'),compact?52:0);
  const actions=panelActions();
  const address=s.network&&s.network!=='Offline'?s.network:tr('Offline','离线');
  const power=s.battery>=0?(s.charging>0?'+':'')+s.battery+'%':'';
  const notice=tr('Notifications','通知')+'   '+s.notices.length;
  let y=top+6+h;
  if(compact) {
    // Keep alerts available even when a short screen omits the status line.
    tile(actions,x+w-96,top+6,50,44,tr('Inbox','通知'),RA_OPEN,RS_NOTICES);
  } else {
    label(x+4,y,w-96,34,address,c.muted,15);
    label(x+w-90,y,86,34,power||s.clock,c.muted,15,true);
    y+=40;
  }
  tile(actions,x,y,half,h,s.dark?tr('Light mode','浅色模式'):tr('Dark mode','深色模式'),
       RA_THEME,+!s.dark,'theme');
  tile(actions,x+half,y,w-half,h,s.ime?tr('Pinyin','拼音输入'):'ABC',RA_IME,0,'keys');
  y+=h;
  if(profiles) {
    [tr('Hybrid','混合'),tr('Desktop','桌面'),tr('Tablet','平板')].forEach((name,i)=>
      tile(actions,x+third*i,y,i===2?w-2*third:third,h,name,RA_PROFILE,i,'',s.profile===i));
    y+=h;
  }
  if(!compact)y+=8;
  Level(actions,x,y,w,h,'sound',tr('Volume','音量'),s.volume,s.volume>=0?RA_VOLUME:0);
  Level(actions,x,y+h,w,h,'light',tr('Brightness','亮度'),s.brightness,s.brightness_control?RA_BRIGHTNESS:0);
  y+=2*h;
  if(!compact) {
    y+=6;
    tile(actions,x,y,w,h,notice,RA_OPEN,RS_NOTICES,'inbox');
    y+=h+6;
  }
  const settings=apps.find(a=>a.name==='settings').id;
  tile(actions,x,y,third,h,tr('Settings','设置'),has(s.available,settings)?RA_LAUNCH:0,settings,'settings');
  tile(actions,x+third,y,third,h,tr('Sleep','待机'),RA_SLEEP,0,'sleep');
  tile(actions,x+third*2,y,w-third*2,h,tr('Lock','锁屏'),s.lock_available?RA_LOCK:0,0,'lock');
  actions.finish();
}
function Notices() {
  const area=panelArea(),{x,w,top,compact}=area;
  const total=s.notices.length,step=compact?60:72;
  const cap=max(1,min(5,floor((H-top-124)/step)));
  const pages=max(1,Math.ceil(total/cap)),page=mod(s.page,pages);
  const visible=s.notices.slice(page*cap,(page+1)*cap);
  const body=max(step,visible.length*step),bottom=top+60+body;
  Panel(area,body+118,tr('Notifications','通知中心')+'   '+total);
  if(!total) {
    panelGlyph('inbox',x+floor(w/2)-9,top+65,c.muted,c.paper);
    label(x,top+86,w,32,tr('Nothing new','暂无通知'),c.muted,15,true);
  }
  visible.forEach((item,i)=>{
    const y=top+56+i*step;
    if(i>0)box(x+4,y,w-8,1,c.line);
    box(x+5,y+15,6,6,i<s.unread?blue:c.line,3);
    label(x+20,y+4,w-92,28,item.title,c.ink,16);
    label(x+w-64,y+4,60,28,item.time,c.muted,13,true);
    label(x+20,y+30,w-24,26,item.body,c.muted,14);
  });
  const actions=panelActions(),edge=pages>1?min(96,floor((w-152)/2)):100;
  tile(actions,x,bottom,edge,48,tr('Back','返回'),RA_OPEN,RS_CONTROL);
  if(pages>1) {
    tile(actions,x+edge,bottom,48,48,'‹',RA_PAGE,-1);
    label(x+edge+48,bottom,w-2*edge-96,48,(page+1)+' / '+pages,c.muted,14,true);
    tile(actions,x+w-edge-48,bottom,48,48,'›',RA_PAGE,1);
  }
  if(total)tile(actions,x+w-edge,bottom,edge,48,tr('Clear','清空'),RA_CLEAR);
  actions.finish();
}
function Toast() {
  // Match the native interlock's hit band for every Dock profile.
  const w=min(W-20,490),x=floor((W-w)/2),y=H-156,id=s.osd_app;
  box(x,y,w,52,c.line,12);
  box(x+1,y+1,w-2,50,navy,11);
  if(id)icon(x+12,y+10,32,id);
  else box(x+14,y+16,4,20,blue,2);
  const start=id?54:30;
  label(x+start,y,w-start-(id?112:12),52,s.osd,barInk,15);
  if(id)button(x+w-106,y+3,98,46,s.osd_cancel?tr('Cancel','取消'):tr('Retry','重试'),
                s.osd_cancel?RA_CANCEL:RA_RETRY,id,true);
}
globalThis.paint=state=>{
  s=state; W=s.width; H=s.height;
  const t=s.theme;
  c=t?{paper:t.bg,ink:t.ink,muted:t.muted,card:t.surface,line:t.border,accent:t.focus}:s.dark?night:light;
  classic=!t||(!t.id&&t.bg===0xfff6f8fc);
  navy=classic?0xff142238:c.paper;
  barInk=classic?0xffffffff:c.ink;
  barCard=classic?0xff29405c:c.card;
  blue=t?t.accent:0xff2462be;
  white=t?t.on_accent:0xffffffff;
  ice=classic?0xffd9e8ff:c.ink;
  const show=(module,node)=>{
    if(!(s.modules&module))return;
    layer=module;
    mount(node);
  };
  show(RS_BAR,<TopBar/>);
  show(RS_SPACES,<Workspaces/>);
  show(RS_DOCK,<Dock/>);
  if(s.osd)show(RS_OSD,<Toast/>);
  if(s.overlay===RS_LAUNCHER)show(RS_LAUNCHER,<Launcher/>);
  if(s.overlay===RS_OVERVIEW)show(RS_OVERVIEW,<Overview/>);
  if(s.overlay===RS_CONTROL)show(RS_CONTROL,<Switches/>);
  if(s.overlay===RS_NOTICES)show(RS_NOTICES,<Notices/>);
  s=null;
};
