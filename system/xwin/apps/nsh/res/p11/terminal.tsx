import { View, Text, mount, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";
import { Page, Button, Field, Label, Row, Toolbar, colors, tr } from "./ui";

const call=(globalThis as any).nativeDaily;
function App() {
  const cmd=signal(""),last=signal(""),output=signal(""),offset=signal(0);
  const started=signal(false),ended=signal(false),msg=signal("");
  const secret=signal(false),grid=signal({rows:0,cols:0});
  setInterval(()=>{
    if(ended())return;
    const text=call("poll");
    if(text===false){ended.set(true);msg.set(tr("Shell closed","终端已退出"));return;}
    if(text!=null){output.set(text);offset.set(0);}
    const s=call("take");
    if(s!=null)cmd.update(c=>c+s.replace(/[\r\n]/g," "));
  },150);
  function run(){
    if(!call("run",cmd()))return msg.set(tr("Wait, or enter a shorter single line","请稍候，或缩短单行命令"));
    if(cmd()&&!secret())last.set(cmd());
    cmd.set("");msg.set("");
  }
  const c=colors();
  const ratio=(globalThis.p12Font||100)/100;
  const rowHeight=Math.max(24,Math.ceil(20*ratio));
  const size=windowSize(),short=size.height<320;
  const rows=Math.max(1,Math.floor((size.height-(short?142:240))/rowHeight));
  const cols=Math.max(8,Math.floor((size.width-64)/(10*ratio))), lines=[];
  if(grid().rows!==rows||grid().cols!==cols){
    const ok=call(started()?"resize":"start",String(rows),String(cols));
    grid().rows=rows;grid().cols=cols;
    if(!started())started.set(true);
    if(!ok)msg.set(tr("PTY unavailable","终端不可用"));
  }
  function copy(){
    const text=cmd()||lines.slice(Math.max(0,end-rows),end).join("\n");
    if(!secret())msg.set(text&&call("copy",text)?tr("Copied","已复制"):tr("Empty or too long","为空或过长"));
  }
  for(const line of output().split("\n")){
    let s="",w=0;
    for(const c of line) {
      const n=c.charCodeAt(0)>255?2:1;
      if(w+n>cols){lines.push(s);s="";w=0;}
      w+=n;s+=c;
    }
    lines.push(s);
  }
  const end=Math.max(1,lines.length-offset());
  return <Page title={tr("Terminal","终端")}>
    <Toolbar>
      <Button label={tr("Recall","历史")} onPress={()=>cmd.set(last())}/>
      <Button label={tr("Clear","清空")} onPress={()=>{call("clear");output.set("");offset.set(0);}}/>
      <Button label={tr("Paste","粘贴")} onPress={()=>call("paste")}/>
      <Button label={tr("Copy","复制")} disabled={secret()} onPress={copy}/>
      <Button label={tr("Private","隐私")} primary={secret()} onPress={()=>{
        secret.set(!secret());cmd.set("");last.set("");msg.set("");
        call("private",secret()?"1":"0");output.set("");offset.set(0);
      }}/>
      <Button label="/" onPress={()=>cmd.update(c=>c+"/")}/>
      <Button label={tr("PgUp","上页")} onPress={()=>offset.set(Math.max(0,Math.min(lines.length-rows,offset()+rows)))}/>
      <Button label={tr("PgDn","下页")} onPress={()=>offset.set(Math.max(0,offset()-rows))}/>
      <Button label={tr("Send","发送")} onPress={()=>{if(cmd()&&call("send",cmd()))cmd.set("");}}/>
      <Button label="Tab" onPress={()=>call("send","\t")}/>
      <Button label="Esc" onPress={()=>call("send","\x1b")}/>
      <Button label="^D" onPress={()=>call("send","\x04")}/>
    </Toolbar>
    <View style={{flex:1,padding:10,backgroundColor:c.terminal_bg??"#15273e",borderRadius:c.radius,overflow:"hidden"}}>
      {lines.slice(Math.max(0,end-rows),end).map((s,i)=><Text key={i} style={{color:c.terminal_fg??"#daf4e9",fontWeight:c.font?"bold":"normal",fontSize:16,height:rowHeight,numberOfLines:1}}>{s||" "}</Text>)}
    </View>
    <Row>
      <Field testID="terminal-command" masked={secret()} style={{flex:1,fontSize:16,
        backgroundColor:c.terminal_bg??c.panel,color:c.terminal_fg??c.ink,placeholderColor:c.terminal_fg??c.muted,
        cursorColor:c.cursor,focusColor:c.cursor}} value={cmd()} placeholder="$" onChange={v=>cmd.set(v)} onSubmit={run}/>
      <Button label={ended()?tr("Close","关闭"):tr("Run","运行")} primary onPress={()=>ended()?currentWindow()?.close():run()}/>
    </Row>
    {(!short||!!msg())&&<Label muted style={{numberOfLines:1}} text={msg()||(cols+" × "+rows+"   "+(secret()?tr("Private input","隐私输入"):tr("Enter to run","回车运行")))}/>}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
