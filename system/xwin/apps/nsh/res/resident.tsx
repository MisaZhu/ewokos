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
function TopBar() {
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
function Workspaces() {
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
  const tablet=s.dock===100,size=tablet?56:48,cell=tablet?82:70;
  let cap=max(1,floor((W-32)/cell));
  if(list.length>cap)cap=max(1,floor((W-128)/cell));
  const pages=Math.ceil(list.length/cap),start=mod(s.dock_page,pages)*cap;
  const visible=list.slice(start,start+cap),left=floor((W-visible.length*cell)/2);
  const extra=pages>1?56:10,base=H-(tablet?56:50),half=cell/2-1;
  box(left-extra,base-half,visible.length*cell+2*extra,half*2,c.paper,22);
  if(pages>1) {
    button(left-48,base-24,44,48,'‹',RA_PAGE,-1);
    button(W-left+4,base-24,44,48,'›',RA_PAGE,1);
  }
  visible.forEach((id,i)=>{
    const x=left+cell/2+i*cell;
    if(s.focused===id)box(x-size/2-5,base-size/2-6,size+10,size+8,c.card,13);
    icon(x-size/2,base-size/2-2,size,id);
    if(has(s.running|s.starting,id))box(x-9,base+size/2,18,4,has(s.starting,id)?0xffd48c26:c.accent,2);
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
  for(const a of apps)if(a.name!=='desktop'&&has(s.available,a.id))
    add(RA_LAUNCH,a.id,a.english,a.chinese,a.name+' '+(aliases[a.name]||''),a);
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
  const words=s.query.trim().toLowerCase().split(/\s+/);
  return rows.filter(r=>words.every(w=>r.match.includes(w)));
}
function Keys({x,y,w}) {
  ['qwertyuiop','asdfghjkl','zxcvbnm'].forEach((row,i)=>{
    const cell=min(54,floor(w/10)),base=x+floor((w-row.length*cell)/2);
    for(let j=0;j<row.length;j++)
      button(base+j*cell,y+46*i,cell,46,row[j],RA_SEARCH,row.charCodeAt(j));
  });
}
function Launcher() {
  const width=min(610,W-16),x=floor((W-width)/2),y=s.bar+12;
  const keys=s.search_keys&&H>=370?138:0;
  const cap=min(8,max(1,floor((H-y-138-keys)/52))),entries=results();
  const count=max(1,Math.ceil(entries.length/cap));
  const index=mod(mod(s.page,count)*cap+s.selected,max(1,entries.length)),p=floor(index/cap);
  const rows=entries.slice(p*cap,(p+1)*cap),selected=index%cap;
  // Keep the text field and touch keys stationary while filtering. Only
  // collapse the result area, so a held key cannot move under the finger.
  const bottom=y+72+max(1,rows.length)*52;
  const keyTop=y+72+cap*52+54;
  box(x,y,width,bottom+(count>1?60:12)-y,c.paper,18);
  box(x+12,y+10,width-80,50,c.card,11);
  label(x+26,y+10,width-198,50,s.query||tr('Search apps and commands','搜索应用与命令'),s.query?c.ink:c.muted,17);
  hit(x+12,y+10,width-190,50,RA_SEARCH,9);
  if(s.query)button(x+width-178,y+10,50,50,'Del',RA_SEARCH,8);
  button(x+width-128,y+10,58,50,'ABC',RA_SEARCH,9,!!s.search_keys);
  button(x+width-62,y+10,50,50,'×',RA_DISMISS);
  if(!rows.length)label(x+20,y+72,width-40,48,tr('No matches','没有匹配的结果'),c.muted,16,true);
  rows.forEach(({op,arg,label:text,app},i)=>{
    const a=i===selected,ry=y+72+i*52;
    if(a)box(x+10,ry,width-20,50,blue,10);
    if(app)icon(x+20,ry+8,34,app.id);
    else label(x+18,ry,38,50,'›',a?white:c.accent,25,true);
    const side=app?(app.multiple?142:70):0;
    label(x+66,ry,width-side-84,50,text,a?white:c.ink,16);
    hit(x+10,ry,width-side-20,50,op,arg,a);
    if(app) {
      if(app.multiple)button(x+width-152,ry+2,72,46,tr('New','新建'),RA_NEW,app.id);
      const pin=has(s.pinned,app.id);
      button(x+width-80,ry+2,68,46,pin?tr('Unpin','取消'):tr('Pin','固定'),pin?RA_UNPIN:RA_PIN,app.id);
    }
  });
  if(count>1) {
    button(x+12,bottom+4,54,48,'‹',RA_PAGE,-1);
    button(x+width-66,bottom+4,54,48,'›',RA_PAGE,1);
    label(x+74,bottom+4,width-148,48,(p+1)+' / '+count+'    '+tr('Apps & commands','应用与命令'),c.muted,14,true);
  }
  if(keys) {
    box(x,keyTop,width,keys+6,c.paper,14);
    return <Keys x={x+12} y={keyTop+2} w={width-24}/>;
  }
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
    box(x,y,w,h,active?blue:barCard,12);
    box(x+6,y+6,w-12,h-48,navy,8);
    preview(x+8,y+8,w-16,h-52,win.id);
    const text=win.title||(apps[win.app-1]?title(apps[win.app-1]):'Wayland');
    if(win.app)icon(x+10,y+h-34,26,win.app);
    label(x+44,y+h-42,w-56,40,win.space+'   '+text+(win.minimized?'  —':''),active?white:barInk);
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
    box(x+2,y,step-4,70,active?blue:c.card,9);
    preview(x+7,y+5,step-14,38,-i-1);
    label(x+4,y+43,step-8,24,(i+1)+' '+name,active?white:c.ink,14,true);
    hit(x,y,step,70,RA_SPACE,i+1);
  });
}
function Panel({heading,children,height}) {
  const w=min(W-16,382),x=W-w-16;
  box(x,56,w,height,c.paper,18);
  label(x+18,60,w-88,50,heading,c.ink,19);
  button(x+w-60,60,48,48,'×',RA_DISMISS);
  return children;
}
// Disabled controls do not consume a keyboard stop. Use the exact same
// hit record for Enter and touch, including when device drivers are absent.
function actionRow(count) {
  let i=0;
  return (x,y,w,h,text,op,arg=0)=>{
    const active=!!op&&i++===mod(s.selected,count);
    button(x,y,w,h,text,op,arg,active,active);
  };
}
function Level({name,value,op,y,action}) {
  const w=min(W-16,382),x=W-w;
  label(x,y,w-152,48,name+(value>=0?'   '+value+'%':'   '+tr('Unavailable','不可用')),c.ink,15);
  action(x+w-146,y,56,48,'−',op,max(0,value-10));
  action(x+w-88,y,56,48,'+',op,min(100,value<0?50:value+10));
}
function Switches() {
  // Keep both controls and notifications at touch size on a 400dp screen.
  const width=min(W-16,382),x=W-width,w=width-32,half=floor(w/2);
  const action=actionRow(4+2*Number(s.volume>=0)+2*Number(!!s.brightness_control)+Number(!!s.lock_available));
  const power=s.battery<0?'':(s.charging>0?'+':'')+s.battery+'%';
  label(x,110,w,30,[s.clock,s.date,s.network,power].filter(Boolean).join('   '),c.muted,14);
  action(x,146,half,48,s.dark?tr('Light theme','浅色模式'):tr('Dark theme','深色模式'),RA_THEME,+!s.dark);
  action(x+half,146,half,48,tr('Settings','设置'),RA_LAUNCH,apps.find(a=>a.name==='settings').id);
  mount(<Level name={tr('Volume','音量')} value={s.volume} op={s.volume>=0?RA_VOLUME:0} y={196} action={action}/>);
  mount(<Level name={tr('Brightness','亮度')} value={s.brightness} op={s.brightness_control?RA_BRIGHTNESS:0} y={246} action={action}/>);
  action(x,296,w,44,tr('Notifications','通知中心')+'   '+s.notices.length,RA_OPEN,RS_NOTICES);
  action(x,340,half,48,tr('Sleep','待机'),RA_SLEEP);
  action(x+half,340,half,48,tr('Lock','锁屏'),s.lock_available?RA_LOCK:0);
}
function Notices() {
  const w=min(W-16,382),x=W-w;
  const cap=max(1,min(5,floor((H-184)/66)));
  const pages=max(1,Math.ceil(s.notices.length/cap)),page=mod(s.page,pages);
  const bottom=114+cap*66;
  if(!s.notices.length)label(x,140,w-32,64,tr('No notifications','暂无通知'),c.muted,16,true);
  s.notices.slice(page*cap,(page+1)*cap).forEach((item,i)=>{
    const y=114+i*66;
    box(x,y,w-32,62,c.card,9);
    label(x+10,y+3,w-118,26,item.title,c.ink,15);
    label(x+w-98,y+3,60,26,item.time,c.muted,13);
    label(x+10,y+29,w-52,28,item.body,c.muted,14);
  });
  const action=actionRow(1+Number(pages>1)+Number(s.notices.length>0));
  action(x,bottom,96,48,tr('Back','返回'),RA_OPEN,RS_CONTROL);
  action(x+98,bottom,w-234,48,tr('Next','下一页'),pages>1?RA_PAGE:0,1);
  action(x+w-134,bottom,102,48,tr('Clear','清空'),s.notices.length?RA_CLEAR:0);
}
function Toast() {
  const w=min(W-20,490),x=(W-w)/2,y=H-s.dock-68;
  box(x,y,w,52,navy,14);
  const id=s.osd_app;
  if(id)icon(x+11,y+10,32,id);
  label(x+(id?54:16),y,w-(id?64:24)-(id?110:0),52,s.osd,barInk,15);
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
  if(s.overlay===RS_CONTROL)show(RS_CONTROL,
    <Panel height={342} heading={tr('Control center','控制中心')}><Switches/></Panel>);
  if(s.overlay===RS_NOTICES)show(RS_NOTICES,
    <Panel height={118+max(1,min(5,floor((H-184)/66)))*66} heading={tr('Notifications','通知中心')}><Notices/></Panel>);
  s=null;
};
