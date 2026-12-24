import { View, signal, windowSize, NativeVirtualList } from "nsh";
import { currentWindow } from "nsh/desktop";
import { Page, Button, Field, Label, Row, Toolbar, colors, tr } from "./ui";

const call=(globalThis as any).nativeDaily;
const join=(p:string,f:string)=>(p==="/"?"":p)+"/"+f;
export function Documents({kind,explorer}) {
  const home=call("home"),dir=signal(home),path=signal(""),entry=signal(""),data=signal("");
  const draft=signal(false),mode=signal(kind==="editor"?"edit":"list"),dialog=signal("");
  const alert=signal(""),items=signal<any[]>([]),first=signal(0),scale=signal(100),size=signal("");
  const started=signal(false),pending=signal("");
  const active=signal(0),tabs=signal<any[]>([{id:0}]),page=signal(0),filter=signal("");
  const viewport=windowSize(),small=viewport.height<320;
  const count=Math.max(1,Math.floor((viewport.height-(small?150:235))/(globalThis.p12Touch?49:46)));
  const single={numberOfLines:1},pitch=globalThis.p12Touch?50:46;
  let scroll;
  function dirty(flag:boolean){
    draft.set(flag);
    call("dirty",flag||tabs().some(t=>t.id!==active()&&t.draft)?"1":"0");
  }
  function snapshot(){
    return {id:active(),dir:dir(),path:path(),data:data(),draft:draft(),mode:mode(),
      items:items(),first:first(),filter:filter()};
  }
  function select(t:any,drop=false){
    if(t.id===active())return dialog.set("");
    if(!call("tab",String(t.id)))return;
    const old=snapshot();
    tabs.set(tabs().filter(a=>!drop||a.id!==old.id).map(a=>a.id===old.id?old:a));
    active.set(t.id);
    dir.set(t.dir);path.set(t.path);data.set(t.data);mode.set(t.mode);
    items.set(t.items);first.set(t.first);filter.set(t.filter);dirty(t.draft);
    dialog.set("");alert.set("");
  }
  function create(){
    let id=0;
    while(tabs().some(t=>t.id===id))id++;
    if(id>=6)return;
    const t={id,dir:dir(),path:"",data:"",draft:false,items:[],first:0,filter:"",
      mode:kind==="editor"?"edit":"list"};
    tabs.set([...tabs(),t]);select(t);call("blank");
    if(t.mode==="list")list(t.dir);
  }
  function showRecent(){
    const paths=call("recent");
    if(!Array.isArray(paths))return alert.set(tr("Recent unavailable","最近记录不可用"));
    filter.set(tr("Recent","最近"));first.set(0);alert.set("");
    items.set(paths.map(p=>({name:p,target:p,dir:false})));
  }
  function find(q:string) {
    const rows=call("list",dir());
    if(!Array.isArray(rows))return alert.set(tr("Cannot read directory","无法读取目录"));
    filter.set(q?"⌕ "+q:"");dialog.set("");alert.set("");first.set(0);
    items.set(rows.filter(f=>f.name.toLowerCase().includes(q.toLowerCase())));
  }
  function input(v:string){data.set(v);dirty(true);}
  function list(p:string) {
    const rows=call("list",p);
    if(!Array.isArray(rows))return alert.set(tr("Cannot read directory","无法读取目录"));
    call("zoom","0");filter.set("");dir.set(p);mode.set("list");first.set(0);
    items.set(rows.sort((a,b)=>a.dir!==b.dir?+b.dir-+a.dir:a.name<b.name?-1:a.name>b.name?1:0));
    alert.set("");dialog.set("");
  }
  if(!started()){started.set(true);if(mode()==="list")list(home);}
  function open(p:string) {
    if(/\.(png|jpe?g|gif|tga)$/i.test(p)){
      const dims=call("image",p);
      if(!dims)return alert.set(tr("Invalid image","图片无效"));
      size.set(dims);scale.set(100);mode.set("image");
    }else{
      const s=call("read",p);
      if(s==null)return alert.set(tr("Open a UTF-8 file up to 65535 bytes","请选择 65535 字节以内 UTF-8 文件"));
      data.set(s);mode.set("edit");
    }
    path.set(p);dirty(false);dialog.set("");alert.set("");
  }
  function ask(d:string){
    entry.set(d==="path"?dir():d==="save"?path()||join(dir(),""):"");dialog.set(d);alert.set("");
  }
  function leave(action:string,force=false) {
    const hasDraft=draft()||(action==="close"&&tabs().some(t=>t.id!==active()&&t.draft));
    if(hasDraft&&!force){pending.set(action);ask("discard");return;}
    if(force)dirty(false);
    dialog.set("");
    if(action==="close"){call("dirty","0");currentWindow()?.close();}
    else if(action==="drop")select(tabs().find(t=>t.id!==active()),true);
    else if(action==="blank"){
      call("blank");path.set("");data.set("");mode.set("edit");alert.set("");
    }else {list(dir());if(!alert())path.set("");}
  }
  function save(p:string,s:string) {
    if(!p)return ask("save");
    const result=call("save",p,s);
    if(result!==true){alert.set(result||tr("Invalid path","路径无效"));return;}
    dirty(false);dialog.set("");mode.set("edit");path.set(p);data.set(s);
    alert.set(tr("Saved and verified","保存并校验成功"));
  }
  function accept() {
    const p=entry();
    if(dialog()==="search")return find(p);
    if(dialog()==="path")return call("list",p)!==null?list(p):open(p);
    if(dialog()==="save")return save(p,data());
    if(!p||p.includes("/")||p==="."||p==="..")return alert.set(tr("Invalid name","名称无效"));
    const target=join(dir(),p);
    if(dialog()==="new"){call("blank");save(target,"");}
    else if(call("mkdir",target))list(dir());
    else alert.set(tr("Cannot create folder","无法创建目录"));
  }
  function zoom(n:number) {
    n=Math.max(25,Math.min(n,400));scale.set(n);call("zoom",String(n));
  }
  setInterval(()=>{
    if(explorer?.busy())return;
    if(call("close"))leave("close");
    else if(kind==="files" && !dialog() && !explorer?.modal()) {
      const requested=call("requested");
      if(requested){
        explorer?.resetNavigation();
        const existing=tabs().find(t=>t.id===active()?path()===requested:t.path===requested);
        if(existing)select(existing);
        else if((draft()||path())&&tabs().length>=6)
          alert.set(tr("Close a tab to open another document","请先关闭一个标签页"));
        else {
          if(draft()||path())create();
          dir.set(requested.slice(0,requested.lastIndexOf("/"))||"/");
          open(requested);
        }
      }
    }
    const s=call("take");
    if(s!=null&&mode()==="edit"&&!dialog()) {
      if(globalThis.nativeFitsText && !globalThis.nativeFitsText(data()+s))
        alert.set(tr("File too large","文件过大"));
      else input(data()+s);
    }
  },200);
  const title=mode()==="image"||(mode()==="list"&&kind==="images")?tr("Images","图片"):mode()==="edit"?tr("Editor","编辑器"):tr("Files","文件");
  const perPage=Math.max(1,Math.min(6,Math.floor((viewport.height-(small?130:185))/56)));
  const start=Math.min(page(),Math.floor((tabs().length-1)/perPage))*perPage;
  const tabButton=<Button label={tr("Tabs ","标签 ")+tabs().length} onPress={()=>{page.set(0);ask("tabs");}}/>;
  if(dialog()==="tabs")return <Page title={tr("Tabs","标签页")}>
    <Row>
      <Button primary label={tr("+ Tab","+ 标签")} disabled={tabs().length>=6} onPress={create}/>
      <Button danger label={tr("Close tab","关闭标签")} disabled={tabs().length===1} onPress={()=>leave("drop")}/>
      <Button label={tr("Back","返回")} onPress={()=>dialog.set("")}/>
    </Row>
    {tabs().slice(start,start+perPage).map(item=>{
      const t=item.id===active()?snapshot():item;
      const name=t.mode==="list"?t.dir:t.path||tr("Untitled","未命名");
      return <Button key={t.id} primary={t.id===active()} label={(t.id+1)+"  "+(t.draft?"* ":"")+name} onPress={()=>select(t)}/>;
    })}
    {tabs().length>perPage&&<Button label="•••" onPress={()=>page.set(start+perPage<tabs().length?start/perPage+1:0)}/>}
  </Page>;
  if(dialog())return <Page title={title}>
    {dialog()==="discard"?<View style={{gap:small?5:12}}>
      <Label text={pending()==="close"?tr("Discard changes in ALL tabs?","放弃全部标签页的更改？"):tr("Discard unsaved changes?","放弃未保存的更改？")}/>
      <Button danger label={tr("Discard","放弃")} onPress={()=>leave(pending(),true)}/>
    </View>:<View style={{gap:small?5:12}}>
      <Label text={dialog()==="search"?tr("Name in current folder","搜索当前目录中的名称"):dialog()==="new"?tr("File name","文件名"):dialog()==="folder"?tr("Folder name","目录名"):tr("Absolute path","完整路径")}/>
      <Field testID={"document-"+dialog()} value={entry()} onChange={v=>entry.set(v)} onSubmit={accept}/>
    </View>}
    <Row>
      {dialog()!=="discard"&&<Button primary label={tr("OK","确定")} onPress={accept}/>}
      <Button label={tr("Cancel","取消")} onPress={()=>{dialog.set("");alert.set("");}}/>
    </Row>
    <Label style={single} text={alert()}/>
  </Page>;
  if(mode()==="image")return <Page title={title}>
    <Row>
      <Button label={tr("Browse","浏览")} onPress={()=>leave("back")}/>
      <Button label="-" onPress={()=>zoom(scale()-25)}/>
      <Button label={tr("Fit","适配")} onPress={()=>zoom(100)}/>
      <Button label="+" onPress={()=>zoom(scale()+25)}/>
      <Label style={{flex:1,...single}} text={(viewport.width<520?"":size()+"   ")+scale()+"%"}/>
    </Row>
  </Page>;
  if(mode()==="edit")return <Page title={title}>
    <Toolbar>
      <Button label={tr("Back","返回")} onPress={()=>leave("back")}/>
      <Button label={tr("New","新建")} onPress={()=>leave("blank")}/>
      <Button primary label={tr("Save","保存")} onPress={()=>save(path(),data())}/>
      <Button label={tr("Save as","另存为")} onPress={()=>ask("save")}/>
      <Button label={tr("Copy","复制")} onPress={()=>alert.set(call("copy",data())?tr("Copied","已复制"):tr("Too long","文本过长"))}/>
      <Button label={tr("Paste","粘贴")} onPress={()=>call("paste")}/>
      {tabButton}
    </Toolbar>
    <Label muted style={single} text={(tabs().length>1?"["+(active()+1)+"] ":"")+(draft()?"* ":"")+(path()||tr("Untitled","未命名"))}/>
    <Field key={active()} testID="editor-text" nativeEditor multiline onLimit={()=>alert.set(tr("File too large","文件过大"))} value={data()} onChange={input}
      style={{flex:1,backgroundColor:colors().editor_bg??colors().panel,color:colors().editor_fg??colors().ink}} placeholder={tr("Start typing...","开始输入…")}/>
    <Label style={single} text={alert()}/>
  </Page>;
  if(explorer){
    const Browser=explorer.component;
    return <Browser home={home} dir={dir()} items={items()} alert={alert} first={first}
      list={p=>{list(p);if(!alert())path.set("");}} open={open}
      active={active()} tabs={tabs()} tabButton={tabButton} ask={ask} recent={showRecent}/>;
  }
  return <Page title={title}>
    <Toolbar>
      <Button label={tr("Up","上级")} onPress={()=>list(dir().slice(0,dir().lastIndexOf("/"))||"/")}/>
      <Button label={tr("Home","主目录")} onPress={()=>list(home)}/>
      <Button label="/" onPress={()=>list("/")}/>
      <Button label={tr("Path","路径")} onPress={()=>ask("path")}/>
      <Button label={tr("New","新建")} primary onPress={()=>ask("new")}/>
      <Button label={tr("Folder","目录")} onPress={()=>ask("folder")}/>
      <Button label={tr("Refresh","刷新")} onPress={()=>list(dir())}/>
      {tabButton}
      <Button label={tr("Search","搜索")} onPress={()=>ask("search")}/>
      <Button label={tr("Recent","最近")} onPress={showRecent}/>
      <Button label={tr("Forget","清历史")} onPress={()=>call("forget")?showRecent():alert.set(tr("Cannot clear","清除失败"))}/>
    </Toolbar>
    <Label style={single} text={alert()||((tabs().length>1?"["+(active()+1)+"] ":"")+(filter()||dir()))}/>
    <NativeVirtualList each={items()} estimatedItemSize={pitch} itemStyle={{height:pitch}}
      resetKey={active()+"|"+dir()+"|"+filter()} initialIndex={first()} ref={v=>scroll=v}
      style={{flex:1}} onScroll={e=>first.set(Math.floor(e.offset.y/(pitch*((globalThis.p12Scale||100)/100))))}>
      {item=>{
        const file=item(),target=file.target||join(dir(),file.name);
        return <Button key={target} label={(file.dir?"/  ":"")+file.name}
          onPress={()=>file.dir?list(target):open(target)}/>;
      }}
    </NativeVirtualList>
    <Row><Button label="<" onPress={()=>scroll?.scrollToIndex({index:Math.max(0,first()-count)})}/>
      <Label text={Math.min(first()+count,items().length)+" / "+items().length}/>
      <Button label=">" onPress={()=>scroll?.scrollToIndex({index:first()+count})}/>
    </Row>
  </Page>;
}
