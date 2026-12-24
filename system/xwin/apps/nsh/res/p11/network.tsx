import { mount, signal, Scroll, View, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Button, Field, Icon, Label, Row, colors, tr } from "@ewok/ui";

const model=signal(p11Service(0));
const selected=signal(""),password=signal(""),message=signal("");
const one={numberOfLines:1},control={height:44,paddingHorizontal:8};
function update(action=0){
  try {
    const next=action===2?p11Service(2,selected(),password()):p11Service(action);
    // A completed request can leave the success notice visible for several polls.
    const connected=(action===2||model().pending)&&next.message==="Wi-Fi connected";
    if(!next.available||!next.rows.some(r=>r.ssid===selected())||connected){
      selected.set("");password.set("");
    }
    if(JSON.stringify(model())!==JSON.stringify(next))model.set(next);
    if(action)message.set("");
  }catch(_){message.set(tr("Unable to contact the network service","无法访问网络服务"));}
}
function choose(ssid){
  selected.set(ssid);password.set("");message.set("");
  setTimeout(()=>{if(ssid===selected())globalThis.nshEdit?.("network-password","focus");},45);
}
function connect(){
  if(!selected()||model().pending)return;
  try {
    const size=encodeURIComponent(password()).replace(/%[A-F0-9]{2}/g,"x").length;
    if(size<8||size>63){
      message.set(tr("Use a passphrase of 8–63 bytes","密码应为 8–63 字节"));return;
    }
    update(2);
  }catch(_){message.set(tr("Invalid passphrase","密码无效"));}
  finally {password.set("");}
}
function shortcut(e){
  if(!e.repeat&&e.modifiers?.control&&e.key.toLowerCase()==="r")update(1);
  if(e.key==="Escape"){password.set("");selected.set("");message.set("");}
}
function translate(s){
  if(!globalThis.p11Chinese)return s;
  return ({
    "Scan requested. Choose a network below.":"已请求扫描，请从下面选择网络。",
    "No Wi-Fi adapter available":"未找到无线网卡",
    "Network no longer available":"所选网络已不可用",
    "The Wi-Fi driver cannot accept spaces in network names or keys.":"此驱动不支持名称或密码中含有空格。",
    "Enter an 8 to 63 character passphrase.":"请输入 8–63 字节的密码。",
    "Connection request failed":"连接请求失败",
    "Connecting...":"正在连接…",
    "Connection not confirmed. Check the adapter and passphrase.":"连接未确认，请检查网卡和密码。",
    "Wi-Fi connected":"无线网络已连接",
    "IP   Network service unavailable":"IP   网络服务不可用",
    "IP   Offline":"IP   未连接"
  })[s]||s;
}
function Bars({level,ink,muted}){
  return <Row style={{gap:3,height:24,alignItems:"flex-end"}}>
    {[1,2,3,4].map(i=><View key={i} style={{width:4,height:5*i,borderRadius:1,backgroundColor:i<=level?ink:muted}}/>)}
  </Row>;
}
function App(){
  setInterval(()=>update(),2500);
  const s=model(),c=colors(),{width,height}=windowSize();
  const available=!!s.available,compact=height<400,pending=!!s.pending;
  const ip=s.address||"IP   Offline",hasIP=!["IP   Offline","IP   Network service unavailable","Offline"].includes(ip);
  const link=available?s.state.replace(/^Wi-Fi\s*/,"").replace(/^connected\b/,tr("Connected","已连接")).replace(/^disconnected\b/,tr("Disconnected","未连接")):
    tr("Adapter unavailable","网卡不可用");
  const notice=message()||translate(s.message)||tr("Select a network to connect","请选择无线网络");
  const rows=s.rows.slice().sort((a,b)=>b.rssi-a.rssi);
  return <View style={{flex:1,backgroundColor:c.bg}} onKeyDown={shortcut}>
    <Row style={{height:compact?64:80,paddingHorizontal:14,backgroundColor:c.panel,gap:12}}>
      <View style={{width:44,height:44,alignItems:"center",justifyContent:"center",backgroundColor:c.bg,borderRadius:c.radius}}>
        <Bars level={available?4:0} ink={c.accent} muted={c.muted}/>
      </View>
      <View style={{flex:1,gap:3}}>
        <Label text={"Wi-Fi   ·   "+link} size={16} style={{...one,fontWeight:"bold"}}/>
        <Label text={translate(ip)} style={{...one,color:hasIP?c.accent:c.muted}} size={14}/>
      </View>
      <Button label={tr("Rescan","重新扫描")} onPress={()=>update(1)} style={{...control,width:106}}/>
    </Row>
    {available&&<Row style={{paddingHorizontal:12,marginTop:10}}>
      <Field testID="network-password" masked value={password()} maxLength={63}
        onChange={v=>{password.set(v);message.set("");}} onSubmit={connect} onKeyPress={shortcut}
        style={{height:44,flex:1}} placeholder={selected()?tr("Passphrase · ","密码 · ")+selected():tr("Choose a network","请选择网络")}/>
      <Button primary disabled={!selected()||pending} label={tr("Connect","连接")} onPress={connect} style={{...control,width:106}}/>
    </Row>}
    <Scroll touchScroll style={{flex:1}}>
      <View style={{paddingHorizontal:Math.max(12,Math.floor((width-800)/2)),paddingVertical:12,gap:10}}>
        {available&&<Row>
          <Label muted text={tr("Available networks","可用网络")+"   "+rows.length} style={{flex:1}} size={14}/>
          {!!selected()&&<Label text={selected()} style={{...one,color:c.accent,flex:1}} size={14}/>}
        </Row>}
        {!rows.length?<View style={{padding:compact?12:22,gap:12,backgroundColor:c.panel,borderRadius:c.radius}}>
          <Label text={available?tr("No networks found","未找到无线网络"):tr("Wi-Fi adapter unavailable","无线网卡不可用")}
            size={20} style={{fontWeight:"bold"}}/>
          <Label muted text={available?tr("Rescan to look for nearby networks.","重新扫描以查看附近的网络。"):
            tr("The wireless device did not respond. Other network interfaces may still provide an IP address.",
               "无线设备未响应。其他网络接口仍可能提供 IP 地址。")}/>
        </View>:rows.map((r,i)=>{
          const active=r.ssid===selected(),ink=active?c.on_accent:c.ink;
          const level=r.rssi>=0?0:r.rssi>=-55?4:r.rssi>=-67?3:r.rssi>=-78?2:1;
          return <Button key={r.ssid+i} primary={active} label={r.ssid} disabled={pending}
            onPress={()=>choose(r.ssid)} style={{height:62,justifyContent:"flex-start",gap:12}}>
            <Bars level={level} ink={active?ink:c.accent} muted={active?c.surface:c.border}/>
            <View style={{flex:1,gap:2}}>
              <Label text={r.ssid} style={{...one,color:ink,fontWeight:"bold"}}/>
              <Label text={r.auth||tr("Unknown security","安全类型未知")} size={13} style={{...one,color:active?ink:c.muted}}/>
            </View>
            <Label text={level?r.rssi+" dBm":"—"} size={14} style={{color:ink}}/>
            <Icon name={active?"check":"right"} tint={ink}/>
          </Button>;
        })}
      </View>
    </Scroll>
    <View style={{paddingHorizontal:14,paddingVertical:10,backgroundColor:c.panel}}>
      <Label size={14} text={!available&&!s.message&&!message()?tr("Ctrl+R   Rescan","Ctrl+R   重新扫描"):notice}/>
    </View>
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
