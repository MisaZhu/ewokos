import { View, mount, signal, Scroll, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, Label, Row, Card, colors, tr, presets } from "@ewok/ui";
import { Showcase } from "./showcase";

const call=(globalThis as any).nativeDaily;
const enabled=!!(globalThis as any).p12Active;
const display=signal(enabled && !!(globalThis as any).p15Fonts),draft=signal(enabled?call("dpi"):3111),message=signal("");
function choose(place:number,n:number) {
  draft.set(draft()+(n-Math.floor(draft()/place)%10)*place);
  message.set("");
}
function save(){
  message.set(call("dpi-save",String(draft()))?
    tr("Saved for next session","已保存，下次会话生效"):tr("Could not save","保存失败"));
}
function Options({children}) {
  if(windowSize().height<500)return <Scroll style={{flex:1}}>
    <View style={{gap:8}}>{children}</View>
  </Scroll>;
  return <View style={{gap:8}}>{children}</View>;
}
function Display(){
  const code=draft();
  const toggle=(place:number,label:string)=>{
    const selected=Math.floor(code/place)%10;
    return <Row>
      <Label text={label} style={{flex:1}}/>
      <Button primary={!!selected} label={selected?tr("On","开"):tr("Off","关")}
        style={{width:100}} onPress={()=>choose(place,1-selected)}/>
    </Row>;
  };
  return <Page title={tr("Display and fonts","显示与字体")}>
    <Options><Card>
      <Label text={tr("Display scale","显示缩放")}/>
      <Row>{[100,150,200].map((s,i)=>
        <Button key={s} style={{flex:1}} primary={Math.floor(code/1000)===i+1}
          label={s+"%"} onPress={()=>choose(1000,i+1)}/>)}</Row>
      <Label text={tr("Text size","字体大小")}/>
      <Row>{[90,100,110,120,130].map((s,i)=>
        <Button key={s} style={{flex:1,paddingHorizontal:0}} primary={Math.floor(code/100)%10===i}
          label={s+"%"} onPress={()=>choose(100,i)}/>)}</Row>
      {toggle(10,tr("Touch optimization","触摸优化"))}
      {toggle(1,tr("Large window controls","大尺寸窗口按钮"))}
    </Card></Options>
    <Label text={message()||tr("Applies next Wayland session","下次 Wayland 会话生效")}/>
    <Row>
      <Button label={tr("Back","返回")} onPress={()=>display.set(false)}/>
      <Button label={tr("Defaults","默认值")} onPress={()=>{draft.set(3111);message.set("");}}/>
      <Button primary label={tr("Save","保存")} onPress={save}/>
    </Row>
  </Page>;
}
const themes=signal(false),showcase=signal(false);
function Themes(){
  const t=colors(), id=t.id??0;
  const result=signal("");
  function send(op:string,n=0) {
    const ok=call("theme",op,String(n));
    result.set(!ok?tr("Theme rejected","无法加载主题"):op==="apply"?tr("Saved","已保存"):"");
    return ok;
  }
  const narrow=windowSize().width<426,cols=narrow?1:2;
  const names=[tr("Light","浅色"),"Endor Classic",tr("Dark","深色"),tr("High contrast","高对比度"),
    ...presets.slice(4,9),tr("Import colors.toml","导入 colors.toml")];
  const swatch=["#2462be","#136246","#87bdff","#ffff00","#9ccfa6","#7aa2f7","#cba6f7","#fabd2f","#88c0d0",t.muted];
  return <Page title={tr("Themes","主题")}>
    <Row style={{gap:8}}>
      <Button label={tr("Back","返回")} style={{width:68,paddingHorizontal:2}} onPress={()=>{if(!t.preview||send("cancel"))themes.set(false);}}/>
      <Button label={tr("Reload","重载")} style={{width:76,paddingHorizontal:2}} onPress={()=>send("reload")}/>
      <Button label={tr("Cancel","取消")} style={{width:76,paddingHorizontal:2}} onPress={()=>send("cancel")}/>
      <Button primary label={tr("Apply","应用")} style={{width:68,paddingHorizontal:2}} onPress={()=>send("apply",id)}/>
    </Row>
    <Options>{Array.from({length:Math.ceil(names.length/cols)},(_,row)=>
      <Row key={row} style={{gap:8}}>
        {names.slice(row*cols,row*cols+cols).map((name,col)=>{
          const i=row*cols+col;
          return <Button key={i} label={name} primary={id===i} style={{width:192,paddingHorizontal:4,justifyContent:"flex-start"}}
            onPress={()=>send("preview",i)}>
            <View style={{width:16,height:16,borderRadius:8,borderWidth:1,borderColor:t.border,backgroundColor:swatch[i]}}/>
            <Label text={name} style={{flex:1,color:id===i?t.on_accent:t.ink,numberOfLines:1}}/>
          </Button>;
        })}
      </Row>)}
    </Options>
    <Label muted text={result()||(t.preview?tr("Preview","预览中"):tr("Select to preview","点击预览"))}/>
  </Page>;
}
function App() {
  const values=signal([-1,-1,-1,0]),initial=signal<number[]|null>(null);
  function refresh() {
    const next=call("query");
    if(enabled && next[4])display.set(true);
    if(next[0]>=0&&!initial()) initial.set(next);
    if(next.join()!==values().join()) values.set(next);
  }
  // Unlike setInterval, NSH timeouts do not occupy a stable hook slot.
  // Schedule initial queries once so settings replies cannot rearm them.
  const started=signal(false);
  if(!started()){
    started.set(true);
    setTimeout(refresh,20);
    setTimeout(refresh,180);
  }
  setInterval(refresh,750);
  function change(i:number,v:number) {
    call("set",String(i),String(Math.min(100,Math.max(0,v))));
    setTimeout(refresh,160);
  }
  function restore() {
    initial()?.slice(0,3).forEach((v,i)=>{if(v>=0&&v!==values()[i])change(i,v);});
  }
  if(showcase()) return <Showcase onClose={()=>showcase.set(false)}/>;
  if(display()) return <Display/>;
  if(themes()) return <Themes/>;
  return <Page title={tr("Desktop settings","桌面设置")}>
    <Row>
      <Button icon="grid" label={tr("Ewok UI","界面组件")} onPress={()=>showcase.set(true)}/>
      <Button icon="settings" label={tr("Themes","主题")} onPress={()=>themes.set(true)}/>
    </Row>
    <Options>{[tr("Appearance","外观"),tr("Volume","音量"),tr("Brightness","亮度")].map((name,i)=>{
      const v=values()[i];
      return <Card key={i}><Row>
        <Label text={name} style={{flex:1}}/>
        {!initial()?<Label muted text={tr("Loading...","正在加载...")}/>:v<0?<Label muted text={tr("Unavailable","不可用")}/>:i===0?
          <Row><Button label={tr("Light","浅色")} primary={!v} onPress={()=>change(i,0)}/>
          <Button label={tr("Dark","深色")} primary={!!v} onPress={()=>change(i,1)}/></Row>:
          <Row><Label text={v+"%"}/>{(i===1||!!values()[3])&&[-10,10].map(delta=>
            <Button label={delta<0?"-10":"+10"} onPress={()=>change(i,v+delta)}/>)}</Row>}
      </Row></Card>;
    })}</Options>
    {enabled?<Row>
      <Button label={tr("Restore",windowSize().width<520?"恢复":"恢复初始设置")} onPress={restore}/>
      <Button primary label={tr("Display and fonts","显示与字体")} onPress={()=>display.set(true)}/>
    </Row>:<Button label={tr("Restore",windowSize().width<520?"恢复":"恢复初始设置")} onPress={restore}/>}
  </Page>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
