import { mount, signal, Scroll, View, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Button, Icon, IconButton, Field, Label, Row, colors, tr } from "@ewok/ui";

const address=signal("about:home"),model=signal(p11Service(1,address()));
const error=signal(""),forward=signal([]),revision=signal(0);
const square={width:44,height:44},single={numberOfLines:1};

function navigate(action,value=0){
  const old=model();
  if(old.loading)return;
  try {
    const next=p11Service(action,value);
    if(action>=1&&action<=3){
      if(next.url!==old.url){
        if(action===2)forward.set([...forward(),old.url].slice(-8));
        else if(action===1&&forward().length&&next.url===forward()[forward().length-1])forward.set(forward().slice(0,-1));
        else forward.set([]);
      }
      address.set(next.url);
    }
    model.set(next);
    revision.update(i=>i+1);
    error.set("");
  }catch(_){error.set(tr("Invalid address","地址无效"));}
}
function submit(){
  const url=address().trim();
  // Don't retain user info in either history stack.
  if(!url||/[\x00-\x1f\x7f]/.test(url)||/^https?:\/\/[^/?#]*@/i.test(url)){
    error.set(tr("Enter an address without credentials","请输入不含凭据的地址"));
    return;
  }
  navigate(1,url);
}
function focus(){
  if(globalThis.nshEdit?.("browser-address","focus")){
    globalThis.nshEditor?.();
    globalThis.nshCommit?.("",2);
  }
}
function shortcut(e){
  if(e.repeat||!e.modifiers?.control)return;
  const key=e.key.toLowerCase(),s=model();
  if(key==="l")focus();
  if(key==="r")navigate(1,s.url);
  if(key==="["&&s.back)navigate(2);
  if(key==="]"&&forward().length)navigate(1,forward()[forward().length-1]);
}
function translated(s){
  if(!globalThis.p11Chinese)return s;
  return ({
    "Welcome":"欢迎使用阅读器",
    "Read local HTML or enter an http:// address above.":"可打开本地 HTML，或在地址栏输入 http:// 地址。",
    "Getting started":"使用指南","Navigation":"浏览网页",
    "Enter an address and press Go.":"输入地址后，点转到或按回车。",
    "Tap Back to return.":"轻点后退返回上一页。",
    "Use absolute local paths and plain HTTP links.":"使用本地绝对路径或 HTTP 链接。",
    "This reader displays text and links. Scripts never run.":"阅读器仅显示文字和链接，不执行页面脚本。",
    "Return to start":"返回主页",
    "HTTPS unavailable. This reader supports HTTP and local files.":"不支持 HTTPS。可打开 HTTP 链接或本地文件。",
    "Enter an absolute HTML file path (max 256 KiB) or an HTTP URL.":"无法打开。请输入本地绝对路径（最大 256 KiB）或 HTTP 地址。",
    "Unable to load page. Check the address and connection.":"加载失败，请检查地址和网络连接。",
    "Unable to start network worker":"无法启动网络服务"
  })[s]||s;
}
function App(){
  setInterval(()=>{
    if(model().loading){
      const next=p11Service(0);
      if(!next.loading)model.set(next);
    }
  },160);
  const s=model(),c=colors(),{width,height}=windowSize();
  const loading=!!s.loading, narrow=width<560, builtIn=s.url==="about:home"||s.url==="about:guide";
  const local=s.url?.startsWith("/"), total=s.total??s.rows.length;
  const failure=error()||(!loading&&!total&&!/^0 lines/.test(s.message)?translated(s.message):"");
  const page=Math.floor((s.prev||0)/8)+1,pages=Math.max(1,Math.ceil(total/8));
  const go=tr("Go","转到"),reload=tr("Reload","刷新");
  const status=loading?tr("Loading…","加载中…"):failure?tr("Unavailable","无法加载"):
    builtIn?tr("Reader","阅读模式"):local?tr("Local file","本地文件"):tr("HTTP · Unencrypted","HTTP · 未加密");
  return <View style={{flex:1,backgroundColor:c.bg}} onKeyDown={shortcut}>
    <Row style={{height:60,paddingHorizontal:8,gap:4,backgroundColor:c.panel}}>
      <IconButton icon="left" label={tr("Back","后退")} disabled={!s.back||loading} onPress={()=>navigate(2)} style={square}/>
      <IconButton icon="right" label={tr("Forward","前进")} disabled={!forward().length||loading} onPress={()=>navigate(1,forward()[forward().length-1])} style={square}/>
      <IconButton icon="home" label={tr("Home","主页")} disabled={loading} onPress={()=>navigate(1,"about:home")} style={square}/>
      <Field testID="browser-address" value={address()} onChange={v=>{address.set(v);error.set("");}}
        onSubmit={submit} onKeyPress={shortcut} maxLength={511} placeholder={tr("HTTP address or local path","HTTP 地址或本地路径")}
        style={{flex:1,height:44,backgroundColor:c.bg}}/>
      <Button label={go} primary disabled={loading} onPress={submit} style={{height:44,width:64,paddingHorizontal:4}}/>
      {!narrow&&<Button label={reload} disabled={loading} onPress={()=>navigate(1,s.url)} style={{height:44,width:98,paddingHorizontal:4}}/>}
    </Row>
    <Scroll key={revision()} touchScroll style={{flex:1}}>
      <View style={{paddingHorizontal:Math.max(16,Math.floor((width-800)/2)),paddingVertical:height<320?10:22,gap:10}}>
        {loading?<Label text={status} muted/>:failure?<View style={{gap:12}}>
          <Label text={tr("Page unavailable","无法打开页面")} size={22} style={{fontWeight:"bold"}}/>
          <Label muted text={failure}/>
          <Row>
            <Button label={tr("Retry","重试")} primary onPress={()=>error()?submit():navigate(1,s.url)} style={{height:44}}/>
            <Button label={tr("Edit address","编辑地址")} icon="edit" onPress={focus} style={{height:44}}/>
          </Row>
        </View>:!total?<Label text={tr("No readable text","无可读文字")} muted/>:
        s.rows.map((r,i)=>{
          const title=builtIn?translated(r.text):r.text;
          return r.link>=0?<Button key={i} label={title} onPress={()=>navigate(3,r.link)}
            style={{height:54,gap:10,paddingHorizontal:14,justifyContent:"flex-start"}}>
            <Icon name="file" tint={c.accent}/><Label text={title} style={{...single,flex:1,color:c.accent}}/>
            <Icon name="right" tint={c.muted}/>
          </Button>:<Label key={i} text={title} size={r.heading?23:16}
            style={{fontWeight:r.heading?"bold":"normal",marginTop:r.heading&&i?10:0}}/>;
        })}
        {builtIn&&<Label muted size={14} text={tr("Ctrl+L   Address      Ctrl+R   Reload","Ctrl+L   地址栏      Ctrl+R   刷新")}/>}
      </View>
    </Scroll>
    <Row style={{height:52,paddingHorizontal:10,backgroundColor:c.panel}}>
      <Label muted style={{...single,flex:1}} text={status} size={14}/>
      <IconButton icon="up" label={tr("Previous","上一页")} disabled={!s.prev||loading} onPress={()=>navigate(4)} style={square}/>
      <Label size={14} text={page+" / "+pages}/>
      <IconButton icon="down" label={tr("Next","下一页")} disabled={!s.next||loading} onPress={()=>navigate(5)} style={square}/>
    </Row>
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
