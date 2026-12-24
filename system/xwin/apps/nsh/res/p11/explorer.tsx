import { View, Image, Scroll, NativeVirtualList, signal, windowSize } from "nsh";
import { Button, Field, Label, Row, Icon, IconButton, Progress, colors, tr } from "./ui";

const fs=globalThis.nativeFiles, call=globalThis.nativeDaily;
const join=(p,f)=>(p==="/"?"":p)+"/"+f;
const base=p=>p.slice(p.lastIndexOf("/")+1)||"/";
const parent=p=>p.slice(0,p.lastIndexOf("/"))||"/";
const single={numberOfLines:1};
const square={width:44,height:44};
const panel=signal(""),name=signal(""),note=signal(""),props=signal(null);
const selected=signal([]),multi=signal(false),clipboard=signal(null);
const grid=signal(false),query=signal(""),recent=signal(false),drawer=signal(false);
const children=signal({}),expanded=signal([]),epoch=signal(1);
const pending=signal(null),progress=signal(0),error=signal(""),over=signal("");
let previous="",lastTap=0;
function bytes(n){
  if(n<1024)return n+" B";
  if(n<1048576)return (n/1024).toFixed(1)+" KiB";
  return (n/1048576).toFixed(1)+" MiB";
}
function picture(path){return /\.(png|jpe?g|gif|tga)$/i.test(path);}
function folderSort(rows){
  return rows.filter(a=>a.dir).sort((a,b)=>a.name<b.name?-1:a.name>b.name?1:0);
}
function resetNavigation(){
  selected.set([]);multi.set(false);query.set("");recent.set(false);
  drawer.set(false);note.set("");over.set("");previous="";
}
function Browser({home,dir,items,alert,first,list,open,active,tabs,ask,recent:showRecent}){
  const {width,height}=windowSize(),wide=width>=760,roomy=width>=550,c=colors();
  const left=wide?212:0,space=width-left;
  const pitch=grid()?116:50,columns=grid()?Math.max(1,Math.floor((space-20)/132)):1;
  const chosen=selected(),many=chosen.length,q=query().trim().toLowerCase();
  const rows=q?items.filter(f=>f.name.toLowerCase().includes(q)):items;
  const path=f=>f.target||join(dir,f.name);
  const inside=p=>p===home||p.startsWith(home+"/");
  const current=chosen[0],job=pending();
  const cancel=()=>{panel.set("");error.set("");name.set("");};
  function reset(){
    resetNavigation();cancel();
  }
  function refresh(folder=dir){
    children.set({});expanded.set([]);epoch.update(n=>n+1);
    reset();list(folder);
  }
  function navigate(p){
    reset();list(p);
  }
  function history(){reset();showRecent();recent.set(true);}
  function toggle(p){
    selected.set(chosen.includes(p)?chosen.filter(a=>a!==p):[...chosen,p]);
    previous="";
  }
  function launch(f){
    if(f.dir)return navigate(path(f));
    reset();open(path(f));
  }
  function tap(f){
    if(multi())return toggle(path(f));
    const p=path(f),now=Date.now();
    if(previous===p&&now-lastTap<480)return launch(f);
    previous=p;lastTap=now;selected.set([p]);note.set("");alert.set("");
  }
  function context(p){
    if(!chosen.includes(p))selected.set([p]);
    previous="";panel.set("selection");
  }
  function askName(op){
    error.set("");name.set(op==="rename"?base(current):"");panel.set(op);
  }
  function stage(op){
    clipboard.set({op,paths:chosen});selected.set([]);multi.set(false);cancel();
    note.set(tr("Ready to paste","可粘贴")+" · "+many);
  }
  function queue(op,paths,dest="",fromClipboard=false){
    if(!paths?.length||pending())return;
    cancel();note.set("");alert.set("");
    pending.set({op,paths,dest,dir,index:0,started:false,fromClipboard});
    progress.set(0);
    panel.set(op==="move"||op==="delete"?"confirm":"running");
  }
  function finish(problem=""){
    const task=pending();pending.set(null);
    if(task.fromClipboard && task.op==="move")clipboard.set(null);
    // Timer closures belong to the first mounted directory. Always return to the operation origin.
    refresh(task.dir);
    if(problem){
      error.set(problem);panel.set("failed");
    } else note.set(tr("Completed","已完成")+" · "+task.paths.length);
  }
  function stop(){
    const item=pending();
    if(item.started)fs("cancel");
    finish(tr("Stopped. Completed changes are kept.","已停止，已完成的更改将保留。"));
  }
  function step(){
    const item=pending();
    if(!item||panel()!=="running")return;
    // Bound the work in each UI tick. The native service owns one stream.
    for(let i=0;i<8;i++){
      const source=item.paths[item.index];
      const dest=item.op==="rename"?item.dest:join(item.dest,base(source));
      const r=item.started?fs("step"):fs(item.op,source,dest);
      if(!r?.ok)return finish(base(source)+" · "+(r?.error||tr("Operation failed","操作失败")));
      item.started=!r.done;
      if(r.done&&++item.index===item.paths.length)return finish();
      progress.set((100*item.index+(r.done?0:r.progress))/item.paths.length);
    }
  }
  setInterval(step,32);
  function submit(){
    const v=name();
    if(panel()==="path"){
      if(!v.startsWith("/"))return error.set(tr("Enter an absolute path","请输入完整路径"));
      if(Array.isArray(call("list",v)))return navigate(v);
      reset();return open(v);
    }
    if(!v.trim()||v.includes("/")||v==="."||v===".."||/[\x00-\x1f]/.test(v))
      return error.set(tr("Invalid name","名称无效"));
    if(panel()==="rename")return queue("rename",[current],join(parent(current),v));
    queue(panel(),[join(dir,v)]);
  }
  function detail(){
    const r=fs("stat",current);
    if(!r?.ok){error.set(r?.error||tr("Unavailable","不可用"));panel.set("failed");return;}
    props.set(r);panel.set("info");
  }
  function drop(p){
    if(panel()||(!wide&&drawer()))return {};
    return {canDrop:v=>inside(p)&&v!==p&&!p.startsWith(v+"/")&&parent(v)!==p,
      onDragOver:()=>over.set(p),onDragLeave:()=>over.set(""),
      onDrop:e=>{over.set("");queue("move",chosen.includes(e.value)?chosen:[e.value],p);}};
  }
  function treeToggle(p){
    if(expanded().includes(p))return expanded.set(expanded().filter(a=>a!==p));
    const a=call("list",p);
    if(!Array.isArray(a))return alert.set(tr("Cannot read folder","无法读取目录"));
    children.set({...children(),[p]:folderSort(a)});
    expanded.set([...expanded(),p]);
  }
  function link(label,p,icon,depth=0){
    const tree=icon==="folder",on=over()===p||(!recent()&&dir===p);
    return <Row key={p} style={{height:44,gap:0,paddingLeft:Math.min(36,depth*10)}}>
      {tree&&<IconButton label={tr("Expand ","展开 ")+label} icon={expanded().includes(p)?"down":"right"}
        style={{...square,borderWidth:0}} onPress={()=>treeToggle(p)}/>}
      <Button label={label} {...drop(p)} onPress={()=>navigate(p)} primary={on}
        style={{height:44,flex:1,borderWidth:0,paddingHorizontal:6,justifyContent:"flex-start"}}>
        {!tree&&<Icon name={icon} tint={on?c.on_accent:c.accent}/>}
        <Label text={label} style={{flex:1,...single,color:on?c.on_accent:c.ink}}/>
      </Button>
    </Row>;
  }
  function sidebar(){
    const tree=[];
    function branch(p,a,depth){
      for(const f of a){
        if(tree.length>=96)return;
        const child=join(p,f.name);
        tree.push(link(f.name,child,"folder",depth));
        if(expanded().includes(child))branch(child,children()[child]||[],depth+1);
      }
    }
    if(!children()[home]){
      const a=dir===home&&!recent()?items:call("list",home);
      children()[home]=folderSort(a||[]);
    }
    branch(home,children()[home],0);
    return <View style={{width:212,backgroundColor:c.panel,padding:10,gap:4}}>
      <Row style={{height:44}}>
        <Label text={tr("Places","位置")} size={20} style={{flex:1,paddingLeft:6,fontWeight:"bold"}}/>
        {!wide&&<IconButton icon="close" label={tr("Close","关闭")} style={square} onPress={()=>drawer.set(false)}/>}
      </Row>
      <Scroll touchScroll style={{flex:1}}>
        {link(tr("Home","主目录"),home,"home")}
        <Button label={tr("Recent","最近")} icon="clock" primary={recent()} onPress={history}
          style={{height:44,borderWidth:0,justifyContent:"flex-start",paddingHorizontal:6}}/>
        {link(tr("Root","根目录"),"/","grid")}
        <Label text={tr("FOLDERS","文件夹")} muted size={13} style={{padding:8}}/>
        {tree}
      </Scroll>
    </View>;
  }
  function row(f){
    const p=path(f),on=chosen.includes(p)||over()===p,ink=on?c.on_accent:c.ink;
    const glyph=f.dir?"folder":picture(p)?"grid":/\.(sh|js|py|tsx|c|h)$/.test(p)?"terminal":"file";
    const thumb=/\.(png|jpe?g)$/i.test(p)&&!f.dir,sz=grid()?62:34;
    const blocked=panel()||(!wide&&drawer());
    const more=blocked?undefined:()=>context(p),dest=f.dir?drop(p):{};
    return <View style={{height:pitch,padding:2}}>
      <Button label={p} key={p} primary={on} onPress={e=>!on&&!f.dir&&!grid()&&e&&e.x>=e.width-44?context(p):tap(f)} onLongPress={more} onContextMenu={more}
        {...dest} dragValue={blocked?undefined:p}
        style={{height:pitch-4,backgroundColor:on?c.accent:c.bg,borderWidth:1,borderColor:on?c.accent:c.bg,
          paddingHorizontal:10,flexDirection:grid()?"column":"row",justifyContent:grid()?"center":"flex-start",gap:8}}>
        {thumb?<Image src={p} fileThumbnail={epoch()} style={{width:sz,height:sz,pointerEvents:"none"}}/>:
          <Icon name={glyph} size={grid()?44:22} tint={on?ink:f.dir?c.accent:c.muted}/>}
        <Label text={base(p)} style={{...single,color:ink,...(grid()?{textAlign:"center",width:"100%"}:{flex:1})}}/>
        {!grid()&&space>=460&&<Label muted={!on} size={14} text={f.dir?tr("Folder","目录"):thumb?tr("Image","图片"):tr("File","文件")}
          style={{width:82,...single,color:on?ink:c.muted}}/>}
        {!grid()&&<Icon name={on?"check":f.dir?"right":"more"} size={18} tint={on?ink:c.muted}/>}
      </Button>
    </View>;
  }
  function dismiss(){
    if(panel()==="running")return stop();
    if(panel()==="confirm")pending.set(null);
    cancel();drawer.set(false);
  }
  function run(command){
    if(command==="open"){
      const row=rows.find(f=>path(f)===current);
      if(row)return launch(row);
      reset();return alert.set(tr("Selection no longer available","原选项已不可用"));
    }
    if(command==="info")return detail();
    if(command==="copy"||command==="move")return stage(command);
    if(command==="delete")return queue("delete",chosen);
    if(command==="rename"||command==="create"||command==="mkdir")return askName(command);
    if(command==="paste"){
      const clip=clipboard();
      if(clip)queue(clip.op,clip.paths,dir,true);
      return;
    }
    if(command==="path"){name.set(dir);panel.set("path");return;}
    cancel();
    if(command==="refresh")refresh();
    if(command==="select"){if(multi())selected.set([]);multi.set(!multi());note.set("");}
    if(command==="all"){multi.set(true);selected.set(rows.map(path));}
    if(command==="tabs"){reset();ask("tabs");}
    if(command==="forget")call("forget")?history():alert.set(tr("Cannot clear","清除失败"));
    if(command==="history")history();
    if(command==="home")navigate(home);
  }
  const actions=panel()==="selection"?[
    ["open",tr("Open","打开"),"right",many!==1],
    ["info",tr("Properties","属性"),"file",many!==1],
    ["copy",tr("Copy","复制"),"copy"],["move",tr("Cut","剪切"),"left"],
    ["rename",tr("Rename","重命名"),"edit",many!==1],
    ["delete",tr("Delete","删除"),"trash"],
    ["all",tr("Select all","全选"),"check"],["select",multi()?tr("Deselect","取消选择"):tr("Multi-select","多选"),"list"]
  ]:[
    ["create",tr("New file","新建文件"),"file"],["mkdir",tr("New folder","新建目录"),"folder"],
    ["paste",tr("Paste","粘贴"),"paste",!clipboard()||recent()],
    ["select",multi()?tr("Deselect","取消选择"):tr("Multi-select","多选"),"check"],
    ["refresh",tr("Refresh","刷新"),"down"],["tabs",tr("Tabs","标签")+" · "+tabs.length,"grid"],
    ["path",tr("Path","路径"),"edit"],["history",tr("Recent","最近"),"clock"],
    ["forget",tr("Clear recent","清除最近"),"trash"],["home",tr("Home","主目录"),"home"]
  ];
  function overlay(){
    const isMenu=panel()==="selection"||panel()==="actions",isJob=panel()==="running"||panel()==="confirm";
    const title={selection:many===1?base(current):tr("Selected","已选择")+" · "+many,
      actions:tr("Files","文件"),create:tr("New file","新建文件"),mkdir:tr("New folder","新建目录"),
      path:tr("Absolute path","完整路径"),rename:tr("Rename","重命名"),info:tr("Properties","属性"),
      confirm:job?.op==="delete"?tr("Delete permanently?","永久删除？"):tr("Move items?","移动项目？"),
      running:tr("Working","正在处理"),failed:tr("Operation stopped","操作已停止")}[panel()];
    const w=Math.min(width-16,400),h=Math.min(height-8,isMenu?354:isJob?196:244);
    const details=props();
    const buttons=[];
    for(let i=0;i<actions.length;i+=2){
      buttons.push(<Row key={i} style={{height:50}}>{actions.slice(i,i+2).map(([id,label,icon,disabled])=>
        <Button key={id} icon={width>=400?icon:null} label={label} disabled={disabled} style={{flex:1,height:44,paddingHorizontal:4}}
          onPress={()=>run(id)}/>)}</Row>);
    }
    return <View style={{position:"absolute",top:Math.floor((height-h)/2),left:Math.floor((width-w)/2),width:w,height:h,
      padding:10,borderRadius:10,borderWidth:1,borderColor:c.border,gap:4,backgroundColor:c.panel}} onPress={()=>{}}>
      <Row style={{height:44}}><Label text={title} size={18} style={{...single,flex:1,fontWeight:"bold"}}/>
        <IconButton icon="close" label={tr("Close","关闭")} style={square} onPress={dismiss}/>
      </Row>
      {isMenu?<Scroll touchScroll style={{flex:1}}>{buttons}</Scroll>:
      panel()==="failed"?<Scroll touchScroll style={{flex:1}}><Label text={error()}/></Scroll>:
      panel()==="info"?<Scroll touchScroll style={{flex:1}}>
        <Label text={current}/>
        <Label muted text={details.dir?tr("Folder","目录"):bytes(details.size)}/>
        <Label muted text={"UID "+details.uid+"   ·   "+tr("Mode ","权限 ")+details.mode.toString(8)}/>
        <Label muted text={details.mtime>0?new Date(details.mtime*1000).toISOString().replace("T"," ").slice(0,19)+" UTC":tr("No timestamp","无时间记录")}/>
      </Scroll>:isJob?<View style={{flex:1,gap:4}}>
        <Scroll touchScroll style={{flex:1}}>
          <Label size={14} text={(job.index+1)+" / "+job.paths.length+"   "+job.paths[job.index]}/>
          <Label muted size={14} text={job.op==="delete"?tr("Includes subfolders and hidden files","包含子目录及隐藏文件"):job.dest}/>
          {panel()==="confirm"&&job.paths.slice(1).map(p=><Label key={p} muted size={14} text={p}/>)}
        </Scroll>
        {panel()==="running"?<Row style={{height:44}}><Progress value={progress()} style={{flex:1}}/>
          <Label text={Math.floor(progress())+"%"}/><Button label={tr("Stop","停止")} onPress={stop}/></Row>:
          <Row style={{height:44}}>
            <Button style={{flex:1,height:44}} label={tr("Cancel","取消")} onPress={dismiss}/>
            <Button style={{flex:1,height:44}} danger={job.op==="delete"} primary={job.op==="move"}
              label={job.op==="delete"?tr("Delete","删除"):tr("Move","移动")} onPress={()=>panel.set("running")}/>
          </Row>}
      </View>:<View style={{flex:1,gap:4}}>
        <Field testID="file-name" value={name()} onChange={name.set} onSubmit={submit} style={{height:44}}/>
        {!!error()&&<Label text={error()} style={{...single,color:c.danger}}/>}
        <Button primary label={tr("OK","确定")} style={{height:44}} onPress={submit}/>
      </View>}
    </View>;
  }
  function keys(e){
    if(e.repeat)return;
    if(e.key==="escape"){
      if(panel()||drawer())dismiss();
      else {selected.set([]);multi.set(false);query.set("");}
      return;
    }
    if(panel()||drawer())return;
    if(e.key==="enter"&&many===1)return run("open");
    if(e.modifiers.control){
      if(e.key==="a")run("all");
      if(e.key==="c"&&many)run("copy");
      if(e.key==="x"&&many)run("move");
      if(e.key==="v"&&!recent())run("paste");
      if(e.key==="l")run("path");
      if(e.key==="r")refresh();
    }
  }
  const parts=dir.split("/").filter(Boolean),trail=[];
  let p="";
  for(const piece of parts){p+="/"+piece;trail.push(p);}
  const bar=tr("Search names","搜索名称");
  return <View style={{flex:1,backgroundColor:c.bg,flexDirection:"row"}}
    captureKeys={["escape","enter","ctrl+a","ctrl+x","ctrl+c","ctrl+v","ctrl+r","ctrl+l"]} onKeyDown={keys}>
    {wide&&sidebar()}
    <View style={{flex:1,paddingHorizontal:10}}>
      <Row style={{height:68,gap:4}}>
        {!wide&&<IconButton icon="menu" label={tr("Places","位置")} style={square} onPress={()=>drawer.set(true)}/>}
        <IconButton icon="up" label={tr("Up","上级")} {...drop(parent(dir))} style={square} onPress={()=>navigate(parent(dir))}/>
        {wide&&!recent()&&trail.slice(-2,-1).map(a=>
          <Button key={a} label={base(a)} style={{width:92,height:44,paddingHorizontal:6}} {...drop(a)} onPress={()=>navigate(a)}/>)}
        {roomy&&<Button label={recent()?tr("Recent","最近"):base(dir)} icon={recent()?"clock":"folder"}
          style={{flex:1,height:44,paddingHorizontal:6}} onPress={()=>run("path")}/>}
        <Field testID="files-search" placeholder={bar} value={query()} style={{flex:roomy?1.25:1,height:44}}
          onChange={v=>{selected.set([]);query.set(v);first.set(0);previous="";}}
          onSubmit={()=>{if(rows.length===1)launch(rows[0]);}}/>
        {!!query()&&<IconButton icon="close" label={tr("Clear","清空")} style={square}
          onPress={()=>{query.set("");selected.set([]);first.set(0);}}/>}
        <IconButton icon={grid()?"list":"grid"} label={grid()?tr("List","列表"):tr("Grid","网格")}
          style={square} onPress={()=>{grid.set(!grid());first.set(0);}}/>
        {roomy&&<IconButton icon="check" primary={multi()} label={tr("Multi-select","多选")} style={square} onPress={()=>run("select")}/>}
        {wide&&<IconButton icon={clipboard()?"paste":"plus"} label={clipboard()?tr("Paste","粘贴"):tr("New","新建")} style={square}
          onPress={()=>clipboard()&&!recent()?run("paste"):askName("create")}/>}
        <IconButton icon="more" style={square} label={tr("Actions","操作")} onPress={()=>panel.set("actions")}/>
      </Row>
      <NativeVirtualList each={rows} numColumns={columns} estimatedItemSize={pitch} itemStyle={{height:pitch}}
        resetKey={active+"|"+dir+"|"+query()+"|"+grid()+"|"+recent()+"|"+epoch()} initialIndex={first()}
        empty={<Label muted text={q?tr("No matches","未找到相关文件"):tr("Nothing here yet","这里还是空的")} style={{padding:16}}/>}
        style={{flex:1}} onScroll={e=>first.set(columns*Math.floor(e.offset.y/(pitch*((globalThis.p12Scale||100)/100))))}>
        {item=>row(item())}
      </NativeVirtualList>
      <Row style={{height:height<270&&!many?28:52}}>
        <Label size={14} muted text={alert()||note()||(many?many+" / "+rows.length+"  "+tr("selected","已选择"):
          rows.length+"  "+tr("items","项")+"    "+(recent()?tr("Recent","最近"):dir))} style={{...single,flex:1}}/>
        {many===1&&<Button primary label={tr("Open","打开")} style={{height:44}} onPress={()=>run("open")}/>}
        {!!many&&<IconButton icon="more" label={tr("Selection","已选项目")} style={square} onPress={()=>panel.set("selection")}/>}
      </Row>
    </View>
    {(panel()||(!wide&&drawer()))&&<View style={{position:"absolute",top:0,left:0,width,height,backgroundColor:"#00000077"}} onPress={dismiss}/>}
    {!wide&&drawer()&&<View style={{position:"absolute",top:0,left:0,height,width:212}}>{sidebar()}</View>}
    {!!panel()&&overlay()}
  </View>;
}
export const explorer={component:Browser,resetNavigation,busy:()=>!!pending(),modal:()=>!!panel()};
