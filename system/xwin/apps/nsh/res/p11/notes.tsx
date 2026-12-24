import { View, Scroll, mount, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";
import { Button, IconButton, Field, Label, Row, colors, tr } from "./ui";

const call=globalThis.nativeDaily;
const records=call("library"), ready=Array.isArray(records);
const library=signal(ready?records.sort((a,b)=>b.rev-a.rev):[]);
const latest=library()[0], text=signal(latest?.text||""), id=signal(latest?.id??-1);
const pending=signal(false), page=signal(0), preview=signal(false), size=signal(17);
const confirm=signal(false);
const query=signal(""), recent=signal(false), drawer=signal(false), menu=signal(false);
const failure=signal(""), notice=signal(ready&&records.damaged?
  tr("Damaged version skipped","已跳过损坏版本"):"");
const uid=signal(0), field=()=>"notes-text-"+uid();
const edit=(op,a)=>globalThis.nshEdit?.(field(),op,a);
let due=0, pasteUntil=0, epoch=0;
const single={flex:1,numberOfLines:1};
const square={width:44,height:44};
function title(s){
  return Array.from(s.slice(0,120).split("\n")[0].replace(/^#+\s*/,"").trim()).slice(0,46).join("")||
    tr("Untitled","无标题");
}
function change(s){
  text.set(s);pending.set(true);notice.set("");
  due=Date.now()+550;call("dirty","1");
}
function save(asCopy=false){
  if(!pending()&&!asCopy)return true;
  const result=call("store",asCopy||id()<0?"new":String(id()),text());
  if(!Number.isInteger(result)||result<0){
    due=0;
    failure.set(result===-2?tr("Changed on disk","磁盘内容已改变"):
      result===-3?tr("Library full","文档库已满"):tr("Could not save","保存失败"));
    return false;
  }
  id.set(result);
  library.set([{id:result,text:text()},...library().filter(r=>r.id!==result)]);
  pending.set(false);failure.set("");notice.set("");call("dirty","0");
  return true;
}
function choose(note){
  if(!save())return;
  id.set(note?.id??-1);text.set(note?.text||"");uid.set(++epoch);
  menu.set(false);drawer.set(false);preview.set(false);query.set("");notice.set("");pasteUntil=0;
  setTimeout(()=>edit("focus"),50);
}
function tick(){
  if(call("close")){
    if(save())currentWindow()?.close();
    else menu.set(true);
    return;
  }
  if(pending()&&due&&Date.now()>=due)save();
  if(pasteUntil){
    const s=call("take");
    if(s!=null){
      pasteUntil=0;
      if(!preview())edit("insert",s);
    }else if(Date.now()>=pasteUntil){
      pasteUntil=0;notice.set(tr("Clipboard unavailable","剪贴板不可用"));
    }
  }
}
function copy(){
  menu.set(false);
  const s=preview()?text():edit("copy")||text();
  notice.set(s&&call("copy",s)?tr("Copied","已复制"):tr("Empty or too long","为空或过长"));
}
function paste(){
  menu.set(false);
  if(!pasteUntil&&call("paste"))pasteUntil=Date.now()+1600;
  else notice.set(tr("Clipboard unavailable","剪贴板不可用"));
}
function toggle(){
  preview.set(!preview());menu.set(false);page.set(0);
}
function shortcut({key}){
  if(key==="s")save();
  if(key==="n")choose(null);
  if(key==="f"){
    drawer.set(true);
    setTimeout(()=>globalThis.nshEdit?.("note-search","focus"),50);
  }
}
function Library({width}){
  const c=colors(), needle=query().trim().toLowerCase();
  const matches=library().filter(row=>!needle||row.text.toLowerCase().includes(needle));
  const showing=recent()?matches.slice(0,8):matches;
  return <View style={{position:"absolute",left:0,top:0,bottom:0,width,padding:12,gap:8,backgroundColor:c.panel}}>
    <Row style={{height:44}}>
      <Label text={tr("Library","便笺库")} size={22} style={{...single,fontWeight:"bold"}}/>
      {width!==240&&<IconButton icon="close" label={tr("Back","返回")} style={square} onPress={()=>drawer.set(false)}/>}
    </Row>
    <Row><Field testID="note-search" placeholder={tr("Search notes","搜索便笺")} value={query()}
      onChange={query.set} onSubmit={()=>{if(showing.length)choose(showing[0]);}}
      style={{height:44,flex:1,backgroundColor:c.bg}}/>
      {!!query()&&<IconButton label={tr("Clear","清空")} icon="close" style={square} onPress={()=>query.set("")}/>}</Row>
    <Row>
      <Button label={tr("All","全部")+" "+library().length} primary={!recent()} onPress={()=>recent.set(false)} style={{flex:1,height:44,paddingHorizontal:2}}/>
      <Button label={tr("Recent","最近")} primary={recent()} onPress={()=>recent.set(true)} style={{flex:1,height:44,paddingHorizontal:2}}/>
    </Row>
    <Scroll key={needle+"-"+recent()} touchScroll style={{flex:1}}>
      <View style={{gap:4}}>
        {showing.map(r=><Button key={r.id} label={title(r.text)} primary={id()===r.id}
          onPress={()=>choose(id()===r.id?{id:id(),text:text()}:r)}
          style={{height:48,paddingHorizontal:8,justifyContent:"flex-start"}}>
          <Label text={title(r.text)} style={{...single,color:id()===r.id?c.on_accent:c.ink}}/>
        </Button>)}
        {!showing.length&&<Label muted text={needle?tr("No results","没有匹配项"):tr("Write a note to save it here.","输入内容后会自动保存。")} style={{padding:8}}/>}
      </View>
    </Scroll>
  </View>;
}
function Markdown(){
  const c=colors(), lines=text().split("\n"), pages=Math.ceil(lines.length/48);
  const start=Math.min(pages-1,page())*48;
  return <View style={{flex:1,padding:12,gap:8,backgroundColor:c.panel,borderRadius:c.radius}}>
    <Scroll key={start} touchScroll style={{flex:1}}>
      <View style={{gap:6}}>
        {lines.slice(start,start+48).map((line,i)=>{
          const h=/^(#{1,3})\s+/.exec(line),quote=/^>\s/.test(line),bold=/^\*\*.+\*\*$/.test(line);
          const content=h?line.slice(h[0].length):quote?line.slice(2):bold?line.slice(2,-2):
            line.replace(/^[-*]\s+/,"• ");
          return <Label key={i} text={content||" "} size={size()+(h?12-h[1].length*2:0)}
            style={{fontWeight:h||bold?"bold":"normal",color:quote?c.muted:c.ink,
              paddingTop:h?8:0,paddingLeft:quote?12:0,backgroundColor:quote?c.bg:c.panel}}/>;
        })}
      </View>
    </Scroll>
    {pages>1&&<Row><IconButton icon="left" label={tr("Previous","上一页")} disabled={!start} onPress={()=>page.set(page()-1)}/>
      <Label text={(start/48+1)+" / "+pages}/>
      <IconButton icon="right" label={tr("Next","下一页")} disabled={start/48+1>=pages} onPress={()=>page.set(page()+1)}/></Row>}
  </View>;
}
function erase(){
  confirm.set(false);
  const result=call("erase",String(id()));
  if(result!==id()){
    notice.set(result===-2?tr("Changed on disk","磁盘内容已改变"):tr("Could not delete","删除失败"));
    return;
  }
  library.set(library().filter(r=>r.id!==id()));
  choose(library()[0]||null);
}
function Actions({width,height}){
  const c=colors(), w=Math.min(324,width-24);
  const button={height:44,flex:1,paddingHorizontal:2};
  if(confirm())return <View style={{position:"absolute",left:0,top:0,right:0,bottom:0,
    alignItems:"center",justifyContent:"center",backgroundColor:"#00000066"}}>
    <View style={{width:w,padding:12,gap:12,backgroundColor:c.panel,borderRadius:c.radius}}>
      <Label text={tr("Delete both versions permanently?","永久删除便笺的两个版本？")} style={{fontWeight:"bold"}}/>
      <Label text={title(text())} muted style={{numberOfLines:1}}/>
      <Row><Button style={button} label={tr("Cancel","取消")} onPress={()=>confirm.set(false)}/>
        <Button danger style={button} label={tr("Delete","删除")} onPress={erase}/></Row>
    </View>
  </View>;
  return <View style={{position:"absolute",left:0,top:0,right:0,bottom:0,backgroundColor:"#00000066"}}
    onPress={()=>menu.set(false)}>
    <View style={{position:"absolute",right:12,top:8,width:w,height:Math.min(height-16,356),
      backgroundColor:c.panel,borderRadius:c.radius,padding:12,gap:8}}>
      <Row><Label text={tr("Note","便笺")} style={single}/><IconButton icon="close" label={tr("Close","关闭")}
        style={square} onPress={()=>menu.set(false)}/></Row>
      <Scroll touchScroll style={{flex:1}}>
        <View style={{gap:8}}>
          <Row>
            <Button style={button} label={tr("Copy","复制")} onPress={copy}/>
            <Button style={button} label={tr("Paste","粘贴")} disabled={preview()} onPress={paste}/>
          </Row>
          <Row>
            <Button style={button} label={tr("Select all","全选")} disabled={preview()} onPress={()=>{menu.set(false);edit("all");}}/>
            <Button style={button} label={tr("Save copy","存为副本")} onPress={()=>{save(true);menu.set(false);}}/>
          </Row>
          <Row>
            <IconButton style={square} icon="minus" label={tr("Smaller","缩小")} disabled={size()<=13} onPress={()=>size.set(size()-2)}/>
            <Label text={tr("Text","字号")+"  "+size()} style={single}/>
            <IconButton style={square} icon="plus" label={tr("Larger","放大")} disabled={size()>=27} onPress={()=>size.set(size()+2)}/>
          </Row>
          <Button style={{height:44}} label={preview()?tr("Plain text","纯文本"):tr("Markdown preview","Markdown 预览")} onPress={toggle}/>
          {id()>=0&&!failure()&&<Button danger style={{height:44}} label={tr("Delete note","删除便笺")}
            onPress={()=>{if(save()){menu.set(false);confirm.set(true);}}}/>}
          {!!failure()&&<Button danger style={{height:44}} label={tr("Discard and close","放弃更改并关闭")} onPress={()=>{call("dirty","0");currentWindow()?.close();}}/>}
        </View>
      </Scroll>
    </View>
  </View>;
}
function App(){
  const {width,height}=windowSize(),wide=width>=840,c=colors(),compact=height<290;
  setInterval(tick,100);
  const state=failure()||notice()||(!ready?tr("Storage unavailable","存储不可用"):
    pending()?tr("Saving…","保存中…"):id()<0?tr("New note","新便笺"):tr("Saved","已保存"));
  return <View style={{flex:1,backgroundColor:c.bg,paddingLeft:wide?240:0}}
    captureKeys={["escape","ctrl+n","ctrl+s","ctrl+f"]}
    onKeyDown={e=>{if(e.key==="escape"){menu.set(false);drawer.set(false);confirm.set(false);}
      else if(!confirm()&&e.modifiers.control&&!e.repeat)shortcut(e);}}>
    <View style={{padding:12,gap:8,flex:1}}>
      <Row style={{height:44,gap:8}}>
        {!wide&&<IconButton icon="list" label={tr("Library","便笺库")} style={square} onPress={()=>drawer.set(true)}/>}
        <IconButton icon="plus" label={tr("New","新建")} style={square} onPress={()=>choose(null)}/>
        <IconButton icon="copy" label={tr("Copy","复制")} style={square} onPress={copy}/>
        <IconButton icon="paste" label={tr("Paste","粘贴")} style={square} onPress={paste} disabled={preview()}/>
        <IconButton icon={preview()?"edit":"file"} primary={preview()} label={preview()?tr("Edit","编辑"):tr("Markdown preview","Markdown 预览")} style={square} onPress={toggle}/>
        <View style={{flex:1}}/>
        <IconButton icon="more" label={tr("Actions","操作")} style={square} onPress={()=>menu.set(true)}/>
      </Row>
      {preview()?<Markdown/>:
        <Field testID={field()} nativeEditor multiline onShortcut={e=>{if(!confirm())shortcut(e);}} readOnly={confirm()}
          onContextMenu={()=>menu.set(true)} onLongPress={()=>menu.set(true)}
          onLimit={()=>notice.set(tr("Note too large","便笺过大"))}
          value={text()} placeholder={tr("Start typing…","开始输入…")} onChange={change}
          style={{flex:1,fontSize:size(),padding:12}}/>}
      {(!compact||!!failure())&&<Row style={{height:24}}>
        <Label muted size={14} text={state} style={single}/>
        {width>480&&<Label muted size={14} text={preview()?"Markdown":tr("Plain text","纯文本")}/>}
      </Row>}
    </View>
    {(wide||drawer())&&<Library width={wide?240:width}/>}
    {(menu()||confirm())&&<Actions width={width} height={height}/>}
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
