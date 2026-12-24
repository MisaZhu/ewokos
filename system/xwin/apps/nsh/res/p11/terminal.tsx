import { View, Input, mount, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";
import { Button, IconButton, Label, Row, colors, tr } from "./ui";

const grid=globalThis.nativeTerm, pty=globalThis.nativePty;
const tabs=signal([]), active=signal(0), zoom=signal(16), menu=signal(false);
const revision=signal(0), notice=signal("");
let expires=0, pinchScale=1;
const current=()=>tabs().find(t=>t.id===active());
const repaint=()=>revision.update(v=>v+1);
function message(text){
  notice.set(text);
  expires=Date.now()+2100;
}
function reset(t){
  grid("close",t.id);
  grid("resize",t.id,t.rows,t.cols);
  t.anchor=null;
  repaint();
}
function change(id){
  pty(active(),"cancel");
  active.set(id);
  menu.set(false);
  notice.set("");
}
function openTab(){
  const id=[0,1,2,3].find(i=>!tabs().some(t=>t.id===i));
  if(id==null)return message(tr("Four tabs maximum","最多四个标签"));
  tabs.set([...tabs(),{id,rows:0,cols:0,hidden:false,ended:false,anchor:null}]);
  change(id);
}
function closeTab(){
  const t=current();
  if(!pty(t.id,"close")&&!t.ended)return message(tr("Shell busy","终端忙"));
  grid("close",t.id);
  const next=tabs().filter(tab=>tab!==t);
  if(!next.length){currentWindow()?.close();return;}
  tabs.set(next);
  change(next[next.length-1].id);
}
function resize(t,rows,cols){
  if(t.rows===rows&&t.cols===cols)return;
  const op=t.rows?"resize":"start";
  if(!grid("resize",t.id,rows,cols)||(!t.ended&&!pty(t.id,op,rows,cols))){
    t.ended=true;
    message(tr("PTY unavailable","无法启动终端"));
  }
  t.rows=rows;
  t.cols=cols;
  t.anchor=null;
}
function drain(t){
  if(t.ended)return;
  const data=pty(t.id,"poll");
  if(data===false)t.ended=true;
  else if(data==null||t.hidden)return;
  else grid("feed",t.id,data);
  if(t.ended||t.id===active())repaint();
}
function poll(){
  if(notice()&&Date.now()>expires)notice.set("");
  for(const t of tabs())drain(t);
  const t=current();
  if(t&&!t.ended){
    const s=pty(t.id,"take");
    if(s){
      const text=s.replace(/[\x00-\x1f\x7f]/g," ");
      send(t.screen?.bracketed?"\x1b[200~"+text+"\x1b[201~":text);
    }
  }
}
function send(text){
  const t=current();
  if(!text||t.ended)return;
  const id=t.id;
  if(!t.hidden){
    const v=t.screen;
    if(v.offset||v.selected){
      grid("scroll",id,-v.offset);
      grid("deselect",id);
      repaint();
    }
    // Remember the start cell only. Copy always reads echoed glyphs, never
    // a mirror of passwords or the bytes written to the slave.
    if(/[\x00-\x1f\x7f]/.test(text))t.anchor=null;
    else if(!t.anchor)t.anchor={x:v.x,y:v.y};
  }
  if(!pty(id,"send",text))return message(tr("Send failed or too long","发送失败或过长"));
  drain(t);
  // Coalesce rapid keystrokes into one extra drain, then return to idle.
  if(!t.pending)t.pending=setTimeout(()=>{
    t.pending=0;
    if(tabs().includes(t))drain(t);
  },12);
}
function selectInput(){
  const t=current();
  if(t.hidden)return;
  const v=grid("view",t.id), a=t.anchor;
  if(a&&!v.offset&&(v.y>a.y||(v.y===a.y&&v.x>a.x))){
    grid("select",t.id,a.x,a.y,v.x?v.x-1:v.cols-1,v.x?v.y:v.y-1);
  }else grid("select",t.id,0,0,v.cols-1,v.rows-1);
  repaint();
}
function copyText(){
  return current().hidden?null:grid("copy",active());
}
function copy(){
  const text=copyText();
  message(text&&pty(active(),"copy",text)?tr("Copied","已复制"):tr("Empty or too long","为空或过长"));
}
function paste(){
  if(!pty(active(),"paste"))message(tr("Paste unavailable","无法粘贴"));
}
function privacy(){
  const t=current();
  if(!pty(t.id,"private",!t.hidden))return message(tr("Try again","请重试"));
  t.hidden=!t.hidden;
  reset(t);
}
function scale(step){
  zoom.set(Math.max(12,Math.min(26,zoom()+step)));
}
function scroll(delta){
  if(!current().hidden&&grid("scroll",active(),delta))repaint();
}
function key(value,ctrl,shift,repeat){
  const ch=String.fromCharCode(value).toLowerCase();
  if(value===27&&menu())return menu.set(false);
  if(ctrl&&value===9){
    const items=tabs(),i=items.indexOf(current());
    return change(items[(i+(shift?-1:1)+items.length)%items.length].id);
  }
  if(ctrl&&shift){
    const action={c:copy,v:paste,t:openTab,w:closeTab,a:selectInput}[ch];
    if(action){if(!repeat)action();return;}
  }
  if(ctrl&&(ch==="="||ch==="+"))return scale(2);
  if(ctrl&&ch==="-")return scale(-2);
  if(ctrl&&ch==="0")return zoom.set(16);
  if(value===259||value===260)return scroll((value===259?1:-1)*current().rows);
  const arrow={4:"C",5:"A",19:"D",24:"B"}[value];
  if(arrow)return send((current().screen?.application?"\x1bO":"\x1b[")+arrow);
  const code={8:"\x7f",9:"\t",13:"\n",27:"\x1b",256:"\x1b[H",257:"\x1b[F",258:"\x1b[3~"}[value];
  if(code)return send(code);
  if(ctrl&&value>=64&&value<=127)return send(String.fromCharCode(value&31));
  // Wayland sends both evdev transitions and a committed text event.
  // Printable text, including IME input, enters through commit() only.
  if(!globalThis.nativeWayland&&!ctrl&&value>=32&&value<=126)send(String.fromCharCode(value));
}
function Grid({rows,cols,cell,height}){
  revision();
  const t=current(),theme=colors();
  resize(t,rows,cols);
  const v=grid("view",t.id);
  t.screen=v?{x:v.x,y:v.y,offset:v.offset,selected:v.selected,
    application:v.application,bracketed:v.bracketed}:null;
  const lines=Array.from({length:rows},()=>[]);
  if(!t.hidden&&v)for(const run of v.runs)lines[run[0]]?.push(run);
  const clamp=(a,n)=>Math.min(n-1,Math.max(0,Math.floor(a)));
  const io={key,copyText,
    commit:(text,command)=>command===2?selectInput():send(command===1?"\x7f":text),
    tap:()=>{menu.set(false);grid("deselect",t.id);repaint();},
    select:(x,y,u,w)=>{
      if(t.hidden)return;
      grid("select",t.id,clamp((x-8)/cell,cols),clamp((y-6)/height,rows),
        clamp((u-8)/cell,cols),clamp((w-6)/height,rows));
      repaint();
    },
    pinch:factor=>{
      pinchScale*=factor;
      if(pinchScale>1.1||pinchScale<.9){scale(pinchScale>1?2:-2);pinchScale=1;}
    }};
  return <View style={{flex:1,overflow:"hidden",backgroundColor:theme.terminal_bg}}>
    <Input testID={"pty-"+t.id} value="" __pty={io}
      onLongPress={()=>menu.set(true)} onWheel={dy=>scroll(-Math.sign(dy)*3)}
      style={{position:"absolute",top:0,left:0,bottom:0,right:0,backgroundColor:theme.terminal_bg}}/>
    {lines.map((runs,i)=><View key={i} __ptyRow={{runs,cell,theme,
      cursor:!t.hidden&&!t.ended&&v?.cursor&&i===v.y?v.x:-1}}
      style={{position:"absolute",left:8,right:8,top:6+i*height,height,fontSize:zoom(),pointerEvents:"none"}}/>)}
    {v?.offset>0&&<View style={{position:"absolute",right:3,width:3,height:18,backgroundColor:theme.accent,
      top:6+Math.round((rows*height-18)*(1-v.offset/Math.max(1,v.history)))}}/>}
    {(t.hidden||t.ended||!!notice())&&<View style={{position:"absolute",bottom:6,right:8,
      backgroundColor:theme.panel,padding:8,borderRadius:theme.radius}}>
      <Label size={14} text={notice()||(t.ended?tr("Shell closed","终端已退出"):
        tr("Hidden · shell history still active","已隐藏 · 仍记录命令历史"))}/>
    </View>}
  </View>;
}
const square={width:44,height:44,paddingHorizontal:0};
function App(){
  if(!tabs().length)openTab();
  setInterval(poll,48);
  const t=current(),c=colors(),{width,height:h}=windowSize();
  const factor=(globalThis.p12Font||100)*zoom()/1600;
  const cell=Math.ceil(10*factor),height=Math.ceil(22*factor);
  const rows=Math.max(1,Math.min(160,Math.floor((h-60)/height)));
  const cols=Math.max(1,Math.min(320,Math.floor((width-16)/cell)));
  const wide=width>=624;
  const tabW=Math.min(172,Math.floor((width-(wide?262:148))/tabs().length));
  const actions=[
    [tr("Copy","复制"),copy],[tr("Paste","粘贴"),paste],[tr("Clear","清屏"),()=>reset(t)],
    [tr("Recall","历史"),()=>send("\x1b[A")],["Tab",()=>send("\t")],["Esc",()=>send("\x1b")],
    ["Ctrl+D",()=>send("\x04")],["/",()=>send("/")],
    [t.hidden?tr("Show","显示"):tr("Hide","隐藏"),privacy],
    ["−",()=>scale(-2)],[zoom()+" px",()=>zoom.set(16)],["+",()=>scale(2)]];
  return <View style={{flex:1,backgroundColor:c.panel}}>
    <Row style={{height:48,gap:2,paddingHorizontal:4}}>
      {tabs().map(tab=><Button key={tab.id} label={tr("Shell ","终端 ")+(tab.id+1)}
        onPress={()=>change(tab.id)} style={{width:tabW,height:44,paddingHorizontal:2,borderWidth:0,
          borderRadius:0,backgroundColor:tab===t?c.terminal_bg:c.panel,borderBottomWidth:3,
          borderBottomColor:tab===t?c.accent:c.panel}}>
        {tabW>=134&&<Label text=">_" style={{color:tab===t?c.accent:c.muted,fontWeight:"bold"}}/>}
        <Label size={14} text={(tabW>=114?tr("Shell ","终端 "):"")+(tab.id+1)+(tab.ended?" ×":tab.hidden?" *":"")}
          style={{color:tab===t?c.terminal_fg:c.muted,numberOfLines:1}}/>
      </Button>)}
      <IconButton icon="plus" label={tr("New tab","新标签")} disabled={tabs().length>=4} style={square} onPress={openTab}/>
      <View style={{flex:1}}/>
      {wide&&<IconButton icon="copy" label={tr("Copy","复制")} style={square} disabled={t.hidden} onPress={copy}/>}
      {wide&&<IconButton icon="paste" label={tr("Paste","粘贴")} style={square} onPress={paste}/>}
      <IconButton icon="more" label={tr("Actions","操作")} style={square} onPress={()=>menu.set(!menu())}/>
      <IconButton icon="close" label={tr("Close tab","关闭标签")} style={square} onPress={closeTab}/>
    </Row>
    <Grid rows={rows} cols={cols} cell={cell} height={height}/>
    {menu()&&<View style={{position:"absolute",top:48,right:0,bottom:0,left:0}} onPress={()=>menu.set(false)}>
      <View style={{position:"absolute",top:0,right:4,padding:4,backgroundColor:c.panel,
        borderRadius:c.radius,gap:2}}>
        {[0,4,8].map(base=><Row key={base} style={{gap:2}}>
          {actions.slice(base,base+4).map(([label,fn],i)=><Button key={i} label={label} disabled={base+i===0&&t.hidden}
            style={{height:44,width:Math.min(110,Math.floor((width-22)/4)),paddingHorizontal:0}}
            onPress={()=>{menu.set(false);fn();}}/>)}
        </Row>)}
      </View>
    </View>}
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
