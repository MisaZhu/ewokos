import { View, signal, windowSize } from "nsh";
import { currentWindow } from "nsh/desktop";
import { Page, Button, Field, Label, Row, Toolbar, colors, tr } from "./ui";

const call=(globalThis as any).nativeDaily;
const join=(p:string,f:string)=>(p==="/"?"":p)+"/"+f;
export function Documents({kind}:{kind:string}) {
  const home=call("home"),dir=signal(home),path=signal(""),entry=signal(""),data=signal("");
  const draft=signal(false),mode=signal(kind==="editor"?"edit":"list"),dialog=signal("");
  const alert=signal(""),items=signal<any[]>([]),first=signal(0),scale=signal(100),size=signal("");
  const started=signal(false),pending=signal("");
  const viewport=windowSize(),small=viewport.height<320;
  const count=Math.max(1,Math.floor((viewport.height-(small?150:235))/(globalThis.p12Touch?49:46)));
  const single={numberOfLines:1};
  function dirty(flag:boolean){draft.set(flag);call("dirty",flag?"1":"0");}
  function input(v:string){data.set(v);dirty(true);}
  function list(p:string) {
    const rows=call("list",p);
    if(!Array.isArray(rows))return alert.set(tr("Cannot read directory","无法读取目录"));
    call("zoom","0");dir.set(p);mode.set("list");first.set(0);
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
    if(draft()&&!force){pending.set(action);ask("discard");return;}
    if(force)dirty(false);
    dialog.set("");
    if(action==="close")currentWindow()?.close();
    else if(action==="blank"){
      call("blank");path.set("");data.set("");mode.set("edit");alert.set("");
    }else list(dir());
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
    if(call("close"))leave("close");
    const s=call("take");
    if(s!=null&&mode()==="edit"&&!dialog())input(data()+s);
  },200);
  const title=mode()==="image"||(mode()==="list"&&kind==="images")?tr("Images","图片"):mode()==="edit"?tr("Editor","编辑器"):tr("Files","文件");
  if(dialog())return <Page title={title}>
    {dialog()==="discard"?<View style={{gap:small?5:12}}>
      <Label text={tr("Discard unsaved changes?","放弃未保存的更改？")}/>
      <Button danger label={tr("Discard","放弃")} onPress={()=>leave(pending(),true)}/>
    </View>:<View style={{gap:small?5:12}}>
      <Label text={dialog()==="new"?tr("File name","文件名"):dialog()==="folder"?tr("Folder name","目录名"):tr("Absolute path","完整路径")}/>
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
    </Toolbar>
    <Label muted style={single} text={(draft()?"* ":"")+(path()||tr("Untitled","未命名"))}/>
    <Field testID="editor-text" multiline value={data()} onChange={input}
      style={{flex:1,backgroundColor:colors().editor_bg??colors().panel,color:colors().editor_fg??colors().ink}} placeholder={tr("Start typing...","开始输入…")}/>
    <Label style={single} text={alert()}/>
  </Page>;
  return <Page title={title}>
    <Toolbar>
      <Button label={tr("Up","上级")} onPress={()=>list(dir().slice(0,dir().lastIndexOf("/"))||"/")}/>
      <Button label={tr("Home","主目录")} onPress={()=>list(home)}/>
      <Button label="/" onPress={()=>list("/")}/>
      <Button label={tr("Path","路径")} onPress={()=>ask("path")}/>
      <Button label={tr("New","新建")} primary onPress={()=>ask("new")}/>
      <Button label={tr("Folder","目录")} onPress={()=>ask("folder")}/>
      <Button label={tr("Refresh","刷新")} onPress={()=>list(dir())}/>
    </Toolbar>
    <Label style={single} text={alert()||dir()}/>
    <View style={{flex:1,gap:5}}>
      {items().slice(first(),first()+count).map(file=>{
        const target=join(dir(),file.name);
        return <Button key={target} label={(file.dir?"/  ":"")+file.name}
          onPress={()=>file.dir?list(target):open(target)}/>;
      })}
    </View>
    <Row><Button label="<" onPress={()=>first.set(Math.max(0,first()-count))}/>
      <Label text={Math.min(first()+count,items().length)+" / "+items().length}/>
      <Button label=">" onPress={()=>{if(first()+count<items().length)first.update(v=>v+count);}}/>
    </Row>
  </Page>;
}
