import { mount, View, Scroll, NativeVirtualList, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";
import { Button, IconButton, Field, Label, Row, Icon, colors, tr } from "./ui";

const call=globalThis.nativeDaily, home=call("home");
const base=p=>p.slice(p.lastIndexOf("/")+1), parent=p=>p.slice(0,p.lastIndexOf("/"))||"/";
const join=(p,n)=>(p==="/"?"":p)+"/"+n;
const one={numberOfLines:1}, square={height:44,width:44}, bar={height:52,gap:4,paddingHorizontal:6};
let serial=0,pasting=null,until=0;
const document=id=>({id,token:"source-"+(++serial),path:"",saved:"",text:"",changed:0,selection:{line:1,column:1}});
const tabs=signal([document(0)]), active=signal(0), version=signal(0), auto=signal(false);
const dialog=signal(""), entry=signal(""), message=signal(""), status=signal("");
const root=signal(home), files=signal({}), expanded=signal([]), filter=signal(""), recent=signal(false);
const hidden=signal(false), drawer=signal(false), search=signal(false), needle=signal(""), replacement=signal("");
const current=()=>tabs().find(t=>t.id===active()), changed=t=>t.saved!==t.text;
const language=t=>t.path.includes(".")?base(t.path).split(".").pop().toLowerCase():"txt";
const title=t=>base(t.path)||tr("Untitled ","未命名 ")+(t.id+1);
const touch=()=>version.update(v=>v+1);
const edit=(op,a,b)=>globalThis.nshEdit?.(current().token,op,a,b);
function notify(text){
  status.set(text);until=Date.now()+3200;
}
function dirty(){
  call("dirty",tabs().some(changed)?"1":"0");touch();
}
function show(name=""){
  dialog.set(name);drawer.set(false);message.set("");
  entry.set(name==="save"?current().path||join(root(),""):name==="open"?join(root(),""):"");
}
function change(t){
  if(!t||!call("tab",String(t.id)))return false;
  active.set(t.id);show();status.set("");search.set(false);pasting=null;
  return true;
}
function add(){
  let id=0;
  while(tabs().some(t=>t.id===id))id++;
  if(id>=6){notify(tr("Close a tab first","请先关闭一个标签"));return false;}
  const t=document(id);
  if(!change(t))return false;
  tabs.set([...tabs(),t]);call("blank");dirty();
  return true;
}
function closeTab(force=false){
  const t=current();
  if(changed(t)&&!force)return show("discard");
  if(tabs().length===1){
    call("blank");tabs.set([document(t.id)]);show();search.set(false);
  }else{
    const rest=tabs().filter(a=>a!==t);
    if(!change(rest[Math.max(0,tabs().indexOf(t)-1)]))return;
    tabs.set(rest);
  }
  dirty();
}
function update(t,text){
  if(text===t.text)return;
  t.text=text;t.changed=Date.now();status.set("");dirty();
}
function load(p){
  const rows=call("list",p);
  if(!Array.isArray(rows))return false;
  rows.sort((a,b)=>a.dir!==b.dir?+b.dir-+a.dir:a.name<b.name?-1:a.name>b.name?1:0);
  files.set({...files(),[p]:rows});return true;
}
function browse(p){
  if(!load(p))return notify(tr("Could not read folder","无法读取目录"));
  root.set(p);expanded.set([]);filter.set("");recent.set(false);show();
  if(windowSize().width<840)drawer.set(true);else hidden.set(false);
}
function open(p){
  const existing=tabs().find(t=>t.path===p);
  if(existing)return change(existing);
  const orig=current(), fresh=!!orig.path||changed(orig);
  if(fresh&&!add())return;
  const t=current(),s=call("read",p);
  if(typeof s!=="string"){
    if(fresh){change(orig);tabs.set(tabs().filter(a=>a!==t));}
    show("error");message.set(tr("Choose a UTF-8 file up to 65,535 bytes.","请选择不超过 65,535 字节的 UTF-8 文本。"));return;
  }
  t.path=p;t.text=t.saved=s;t.token="source-"+(++serial);t.selection={line:1,column:1};
  show();search.set(false);dirty();
}
function save(path,automatic=false,t=current()){
  if(!path)return show("save");
  const result=tabs().some(a=>a!==t&&a.path===path)?tr("Already open in another tab","该文件在另一标签中打开"):call("save",path,t.text);
  if(result!==true){
    if(automatic)auto.set(false);
    show("error");message.set((automatic?tr("Auto-save stopped. ","自动保存已停止。 "):"")+(result||tr("Could not save","保存失败")));return;
  }
  const newPath=path!==t.path;
  t.path=path;t.saved=t.text;t.changed=0;dirty();
  if(!automatic)show();
  if(newPath){load(parent(path));if(recent())history();}
  notify(automatic?tr("Auto-saved","已自动保存"):tr("Saved and verified","已保存并校验"));
}
function history(){
  const paths=call("recent");
  if(!Array.isArray(paths))return notify(tr("Recent unavailable","最近记录不可用"));
  files.set({...files(),recent:paths.map(path=>({name:path,path}))});
  filter.set("");recent.set(true);
}
function selection(t,s){
  if(s.line&&JSON.stringify(t.selection)!==JSON.stringify(s)){t.selection=s;touch();}
}
function tick(){
  if(call("close"))return show("close");
  const s=call("take");
  if(s!=null){
    if(pasting===current()&&!dialog())edit("insert",s);
    pasting=null;
  }
  if(status()&&Date.now()>=until)status.set("");
  if(!auto()||dialog())return;
  const prev=current();
  for(const t of tabs()){
    if(!t.path||!changed(t)||Date.now()-t.changed<1200)continue;
    if(t!==prev&&!call("tab",String(t.id)))continue;
    save(t.path,true,t);
    if(t!==prev){
      call("tab",String(prev.id));
      if(dialog())message.set(title(t)+" · "+message());
    }
    break;
  }
}
function seek(back=false){
  const q=needle(),t=current(),s=edit("state")||t.selection;
  if(!q)return;
  let i=back?(s.start>0?t.text.lastIndexOf(q,s.start-1):-1):t.text.indexOf(q,s.end||0);
  if(i<0)i=back?t.text.lastIndexOf(q):t.text.indexOf(q);
  if(i<0)return notify(tr("No matches","没有匹配"));
  edit("mark",i,i+q.length);notify(tr("Match · ","匹配 · ")+(i+1));
}
function replace(all){
  const q=needle(),v=replacement(),t=current(),s=edit("state")||t.selection;
  if(!q)return;
  if(all){
    const parts=t.text.split(q);
    if(parts.length===1)return notify(tr("No matches","没有匹配"));
    const length=t.text.length+(parts.length-1)*(v.length-q.length);
    if(length>65535)return notify(tr("Result too large","结果过长"));
    const next=parts.join(v);
    if(globalThis.nativeFitsText&&!nativeFitsText(next))return notify(tr("Result too large","结果过长"));
    edit("select",0,t.text.length);edit("insert",next);
  }else{
    if(t.text.slice(s.start,s.end)!==q){seek();return;}
    edit("insert",v);
  }
}
function run(op){
  const t=current();
  const fromMenu=dialog()==="menu";
  show();
  if(op==="save")return save(t.path);
  if(op==="new")return add();
  if(op==="drop")return closeTab();
  if(op==="auto"){auto.set(!auto());return notify(auto()?tr("Auto-save · named files","自动保存 · 仅已命名文件"):tr("Auto-save off","已关闭自动保存"));}
  if(op==="find"){
    search.set(true);
    setTimeout(()=>{if(search()&&!dialog())globalThis.nshEdit?.("find","focus");},50);
    return;
  }
  if(op==="copy")return notify(call("copy",edit("copy")??t.text)?tr("Copied","已复制"):tr("Empty or too long","为空或过长"));
  if(op==="paste"){if(call("paste"))pasting=t;else notify(tr("Clipboard unavailable","剪贴板不可用"));return;}
  if(op==="saveas"||op==="open")return show(op==="saveas"?"save":"open");
  if(fromMenu)setTimeout(()=>{if(t===current()&&!dialog())edit(op);},35);
  else edit(op);
}
function shortcut({key,shift}){
  if(dialog())return;
  if(key==="tab"){
    const i=tabs().indexOf(current());
    return change(tabs()[(i+(shift?-1:1)+tabs().length)%tabs().length]);
  }
  const cmd={s:shift?"saveas":"save",n:"new",o:"open",w:"drop",f:"find",h:"find"}[key];
  if(cmd)run(cmd);
}
function Project(){
  const c=colors(),out=[],q=filter().toLowerCase(),narrow=windowSize().width<840;
  if(!files()[root()]&&!load(root()))files()[root()]=[];
  function append(p,depth){
    for(const f of files()[p]||[]){
      const path=f.path||join(p,f.name);
      if(!q||f.name.toLowerCase().includes(q))out.push({path,depth,name:f.name,dir:f.dir});
      if(f.dir&&expanded().includes(path))append(path,depth+1);
    }
  }
  append(recent()?"recent":root(),0);
  function choose(f){
    if(!f.dir)return open(f.path);
    const a=expanded();
    if(a.includes(f.path))return expanded.set(a.filter(p=>p!==f.path));
    if(load(f.path))expanded.set([...a,f.path]);else notify(tr("Unreadable folder","目录不可读"));
  }
  return <View style={{width:narrow?windowSize().width:240,backgroundColor:c.panel}}>
    <Row style={bar}>
      <IconButton label={tr("Parent","上级")} icon="up" style={square} onPress={()=>browse(parent(root()))}/>
      <Label text={recent()?tr("Recent","最近"):base(root())||"/"} style={{flex:1,...one,fontWeight:"bold"}}/>
      <IconButton label={tr("Recent","最近")} icon="clock" style={square} primary={recent()} onPress={()=>recent()?browse(root()):history()}/>
      <IconButton label={tr("Hide","收起")} icon="left" style={square} onPress={()=>{drawer.set(false);hidden.set(true);}}/>
    </Row>
    <Field testID="project-filter" value={filter()} onChange={filter.set} onSubmit={()=>{if(out.length)choose(out[0]);}}
      placeholder={tr("Filter files","筛选文件")} style={{marginHorizontal:8,height:44,backgroundColor:c.bg}}/>
    <NativeVirtualList each={out} estimatedItemSize={44} itemStyle={{height:44}}
      resetKey={root()+"|"+q+"|"+recent()} style={{flex:1}}>
      {item=>{
        const f=item(),on=f.path===current().path;
        return <Button label={f.path} primary={on} onPress={()=>choose(f)}
          style={{height:44,borderWidth:0,justifyContent:"flex-start",paddingLeft:8+Math.min(64,f.depth*14)}}>
          <Icon name={f.dir?expanded().includes(f.path)?"down":"right":"file"} size={18} tint={on?c.on_accent:c.muted}/>
          <Label text={f.name} style={{flex:1,...one,color:on?c.on_accent:c.ink}}/>
        </Button>;
      }}
    </NativeVirtualList>
    {!out.length&&<Label muted text={tr("No files","无文件")} style={{padding:10}}/>}
    <Row style={bar}>
      <IconButton label={tr("Home","主目录")} icon="home" style={square} onPress={()=>browse(home)}/>
      <IconButton label={tr("Refresh","刷新")} icon="down" style={square} onPress={()=>browse(root())}/>
      <Button label={tr("Open path","打开路径")} style={{height:44,flex:1}} onPress={()=>show("open")}/>
    </Row>
  </View>;
}
function Modal(){
  const c=colors(),d=dialog(),w=windowSize().width;
  const commands=[
    ["saveas",tr("Save as","另存为")],["open",tr("Open path","打开路径")],
    ["undo",tr("Undo","撤销")],["redo",tr("Redo","重做")],
    ["indent",tr("Indent","缩进")],["outdent",tr("Outdent","取消缩进")],
    ["copy",tr("Copy","复制")],["paste",tr("Paste","粘贴")],
    ["find",tr("Find","查找")],["drop",tr("Close tab","关闭标签")],
    ["auto",tr("Auto-save","自动保存")+(auto()?" ✓":"")],["new",tr("New tab","新标签")]];
  function accept(){
    const p=entry();
    if(!p.startsWith("/")||/[\0\r\n]/.test(p))return message.set(tr("Enter an absolute path","请输入完整路径"));
    if(d==="save")return save(p);
    if(Array.isArray(call("list",p)))return browse(p);
    open(p);
  }
  return <View style={{position:"absolute",left:0,right:0,top:0,bottom:0,backgroundColor:"#00000077",justifyContent:"center",alignItems:"center"}} onPress={()=>show()}>
    <View onPress={()=>{}} style={{width:Math.min(w-24,446),height:Math.min(windowSize().height-16,d==="menu"?384:202),
      padding:10,gap:6,backgroundColor:c.panel,borderColor:c.border,borderWidth:1,borderRadius:c.radius}}>
      <Row style={{height:44}}>
        <Label text={d==="save"?tr("Save as","另存为"):d==="open"?tr("Open path","打开路径"):d==="menu"?tr("Actions","操作"):
          d==="close"?tr("Discard ALL drafts?","放弃全部草稿？"):d==="discard"?tr("Discard edits?","放弃修改？"):tr("Editor","编辑器")}
          size={19} style={{flex:1,fontWeight:"bold"}}/>
        <IconButton icon="close" label={tr("Cancel","取消")} style={square} onPress={()=>show()}/>
      </Row>
      {d==="menu"?<Scroll touchScroll style={{flex:1}}>
        {commands.filter((_,i)=>i%2===0).map((_,i)=><Row key={i} style={{height:50}}>
          {commands.slice(i*2,i*2+2).map(([op,label])=><Button key={op} label={label} onPress={()=>run(op)} style={{flex:1,height:44}}/>)}
        </Row>)}
      </Scroll>:d==="close"||d==="discard"?<Button danger label={tr("Discard","放弃")} style={{height:44}} onPress={()=>{
        if(d==="close"){call("dirty","0");currentWindow()?.close();}else closeTab(true);
      }}/>:d!=="error"?<View style={{gap:6}}>
        <Field testID={"doc-"+d} value={entry()} onChange={entry.set} onSubmit={accept} style={{height:44,backgroundColor:c.bg}}/>
        <Button label={tr("OK","确定")} primary style={{height:44}} onPress={accept}/>
      </View>:null}
      {!!message()&&<Label text={message()} style={{fontSize:14}}/>}
    </View>
  </View>;
}
function App(){
  setInterval(tick,180);version();
  const c=colors(),{width,height}=windowSize(),wide=width>=840,side=wide&&!hidden();
  const space=width-(side?240:0),room=space>=606,small=space<470,t=current(),s=t.selection;
  const actions=room?8:small?4:5,slots=Math.max(1,Math.floor((space-10-actions*48)/118));
  const start=Math.max(0,tabs().indexOf(t)-slots+1);
  const panel=()=>show("menu");
  const icon=(name,label,fn,primary=false)=><IconButton icon={name} label={label} style={square} primary={primary} onPress={fn}/>;
  return <View style={{flex:1,flexDirection:"row",backgroundColor:c.bg}} captureKeys={["escape"]}
    onKeyDown={e=>{if(e.key==="escape"){show();drawer.set(false);search.set(false);}else if(e.modifiers.control&&!e.repeat)shortcut({key:e.key,shift:e.modifiers.shift});}}>
    {(side||(!wide&&drawer()))&&<Project/>}
    <View style={{flex:1,overflow:"hidden"}}>
      <Row style={{...bar,backgroundColor:c.panel}}>
        {icon("folder",tr("Project","项目"),()=>wide?hidden.set(!hidden()):drawer.set(!drawer()))}
        <Row style={{flex:1,gap:2}}>
          {tabs().slice(start,start+slots).map(a=><Button key={a.id} primary={a===t} label={title(a)} onPress={()=>change(a)}
            style={{flex:1,height:44,paddingHorizontal:6,borderWidth:0,borderRadius:4,backgroundColor:a===t?c.editor_bg:c.panel}}>
            <View style={{width:8,height:8,borderRadius:4,backgroundColor:changed(a)?c.accent:a===t?c.editor_bg:c.panel,pointerEvents:"none"}}/>
            <Label text={title(a)} style={{...one,flex:1,color:a===t?c.accent:c.muted}}/>
          </Button>)}
          {tabs().length>slots&&icon("right",tr("Next tab","下一标签"),()=>shortcut({key:"tab"}))}
        </Row>
        {icon("plus",tr("New tab","新标签"),()=>add())}
        {!small&&icon("search",tr("Find","查找"),()=>search.set(!search()),search())}
        {room&&icon("copy",tr("Copy","复制"),()=>run("copy"))}
        {room&&icon("paste",tr("Paste","粘贴"),()=>run("paste"))}
        {room&&icon("edit",tr("Save as","另存为"),()=>show("save"))}
        {icon("save",tr("Save","保存"),()=>save(t.path),changed(t))}
        {icon("more",tr("Actions","操作"),panel)}
      </Row>
      {search()&&<View style={{paddingHorizontal:6,gap:4}}>
        <Row style={{height:44}}>
          <Field testID="find" placeholder={tr("Find","查找")} value={needle()} onChange={needle.set} onSubmit={()=>seek()} style={{flex:1,height:44}}/>
          {icon("up",tr("Previous","上一个"),()=>seek(true))}
          {icon("down",tr("Next","下一个"),()=>seek())}
          {icon("close",tr("Close","关闭"),()=>search.set(false))}
        </Row>
        <Row style={{height:44}}>
          <Field testID="replace" placeholder={tr("Replace","替换")} value={replacement()} onChange={replacement.set} onSubmit={()=>replace(false)} style={{flex:1,height:44}}/>
          <Button label={tr("Replace","替换")} onPress={()=>replace(false)} style={{height:44}}/>
          <Button label={tr("All","全部")} onPress={()=>replace(true)} style={{height:44}}/>
        </Row>
      </View>}
      <Field key={t.token} testID={t.token} disabled={!!dialog()&&dialog()!=="menu"} readOnly={dialog()==="menu"} nativeEditor multiline codeEditor lineNumbers language={language(t)} indentSize={2}
        onContextMenu={panel} onLongPress={panel} onSelectionChange={s=>selection(t,s)} onShortcut={shortcut}
        onLimit={()=>notify(tr("File too large","文件过大"))} value={t.text} onChange={v=>update(t,v)}
        style={{flex:1,borderRadius:0,fontSize:16,backgroundColor:c.editor_bg,color:c.editor_fg}} placeholder={tr("Start typing...","开始输入…")}/>
      <Row style={{height:30,paddingHorizontal:10,backgroundColor:c.panel}}>
        <Label muted size={13} text={status()||t.path||title(t)} style={{...one,flex:1}}/>
        {auto()&&<Label size={13} text={tr("Auto","自动")} style={{color:c.accent}}/>}
        {!small&&<Label muted size={13} text={language(t).toUpperCase()+"   UTF-8"} style={{...one}}/>}
        <Label size={13} text={tr("Ln ","行 ")+s.line+tr("  Col ","  列 ")+s.column}/>
      </Row>
    </View>
    {!!dialog()&&<Modal/>}
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
