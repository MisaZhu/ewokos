// The theme service owns active/preview state. Only DPI changes are staged
// in the client, as these take effect at the next Wayland login.
import { View, Scroll, signal, windowSize } from "nsh";
import { Button, Icon, IconButton, Row, Label, colors, tr } from "@ewok/ui";

const call=(globalThis as any).nativeDaily;
const scaleEnabled=!!globalThis.p12Active;
const palettes=[
  ["#f6f8fc","#e4ebf5","#2462be","#172841"],
  ["#faf6e9","#e5ebd7","#136246","#19332a"],
  ["#192b40","#293f59","#87bdff","#f1f6ff"],
  ["#000000","#121212","#ffff00","#ffffff"],
  ["#171e1a","#202a24","#9ccfa6","#e4ede6"],
  ["#1a1b26","#24283b","#7aa2f7","#c0caf5"],
  ["#1e1e2e","#313244","#cba6f7","#cdd6f4"],
  ["#282828","#3c3836","#fabd2f","#ebdbb2"],
  ["#2e3440","#3b4252","#88c0d0","#eceff4"]
];
const unit={height:44,paddingHorizontal:4};
const one={numberOfLines:1};
function geometry(){
  const width=windowSize().width;
  return width>=768?width-228:width;
}
function Header({title,onClose,children}){
  const width=geometry();
  return <Row style={{gap:6,height:44}}>
    <IconButton label={tr("Back","返回")} icon="left" onPress={onClose} style={unit}/>
    <View style={{flex:1}}>
      {width>=500&&<Label size={22} text={title} style={{...one,fontWeight:"bold"}}/>}
    </View>
    {children}
  </Row>;
}

function Swatch({id,name,select}){
  const t=colors(),active=t.id===id;
  const swatch=palettes[id]||(active?[t.bg,t.surface,t.accent,t.ink]:null);
  return <Button label={name} onPress={()=>select(id)}
    style={{flex:1,height:80,paddingHorizontal:10,borderWidth:active?2:1,
      borderColor:active?t.accent:t.border,backgroundColor:t.panel}}>
    <View style={{flex:1,gap:8}}>
      {swatch?<Row style={{gap:0}}>
        {swatch.map((color,i)=><View key={i} style={{flex:i===0?3:i===1?2:1,height:24,backgroundColor:color}}/>)}
      </Row>:<Icon name="folder" tint={t.accent} size={24}/>}
      <Row style={{gap:4}}>
        <Label text={name} size={14} style={{flex:1,...one,color:active?t.accent:t.ink}}/>
        {active&&<Icon name="check" size={16} tint={t.accent}/>}
      </Row>
    </View>
  </Button>;
}
function Choices({title,items,current,select,disabled=false}){
  const wide=geometry()>=520;
  return <View style={{flexDirection:wide?"row":"column",gap:8,alignItems:wide?"center":"stretch"}}>
    <Label text={title} style={wide?{width:134}:one}/>
    <Row style={{gap:6,...(wide?{flex:1}:{})}}>
      {items.map((name,index)=><Button key={index} label={name}
        primary={index===current} disabled={disabled} style={{...unit,flex:1,paddingHorizontal:0}}
        onPress={()=>select(index)}/>)}
    </Row>
  </View>;
}

export function Appearance({onClose}){
  const t=colors(),message=signal("");
  const width=geometry(),wide=width>=520;
  const cell=Math.max(178,Math.round(168*(globalThis.p12Font||100)/100));
  const cols=Math.max(1,Math.min(5,Math.floor((width-24)/cell)));
  const names=[tr("Light","浅色"),tr("Endor Classic","经典 Endor"),tr("Dark","深色"),
    tr("Contrast","高对比度"),"Ewok Endor","Tokyo Night","Mocha","Gruvbox","Nord",
    tr("Import TOML","导入配色")];
  function request(op,id=0){
    const ok=call("theme",op,String(id));
    message.set(ok?(op==="apply"?tr("Saved","已保存"):op==="reload"?tr("Reloaded","已重载"):""):
      id===9?tr("Check colors.toml and colour contrast","请检查 colors.toml 和配色对比度"):
        tr("Could not change theme","未能更改主题"));
    return ok;
  }
  function change(field,value){
    const ok=call("customize",String(field),String(value));
    message.set(ok?tr("Saved","已保存"):tr("Could not save style","样式保存失败"));
  }
  const swatch=(id)=> <Swatch key={id} id={id} name={names[id]} select={v=>request("preview",v)}/>;
  const choice=(field,title,items,current)=>
    <Choices title={title} items={items} current={current} disabled={!!t.preview} select={v=>change(field,v)}/>;
  return <View style={{flex:1,padding:width<360?8:16,gap:12,backgroundColor:t.bg}}>
    <Header title={tr("Appearance","外观")} onClose={onClose}>
      <Button label={tr("Reload","重载")} style={{...unit,width:wide?84:74}} onPress={()=>request("reload")}/>
      <Button label={tr("Cancel","取消")} style={{...unit,width:wide?84:74}} disabled={!t.preview} onPress={()=>request("cancel")}/>
      <Button label={tr("Apply","应用")} style={{...unit,width:wide?84:68}} primary disabled={!t.preview} onPress={()=>request("apply",t.id)}/>
    </Header>
    <Scroll key="appearance" touchScroll style={{flex:1}}>
      <View style={{gap:10,paddingBottom:12}}>
        {Array.from({length:Math.ceil(names.length/cols)},(_,row)=>
          <Row key={row} style={{gap:10}}>
            {Array.from({length:cols},(_,col)=>row*cols+col<names.length?
              swatch(row*cols+col):<View key={col} style={{flex:1}}/>)}
          </Row>)}
        <Label muted size={14} text={message()||(t.preview?tr("Preview · Apply or cancel to edit styles","预览中 · 应用或取消后可编辑样式"):
          tr("Import from ~/.config/ewdesktop/colors.toml","从 ~/.config/ewdesktop/colors.toml 导入"))}/>
        <View style={{height:1,backgroundColor:t.border}}/>
        {choice(1,tr("Wallpaper","壁纸"),["Endor",tr("Dawn","晨曦"),tr("Solid","纯色")],t.wallpaper)}
        {choice(2,tr("Icons","图标"),[tr("Neutral","素色"),tr("Accent","强调色")],t.icons)}
        {choice(3,tr("Font weight","字重"),[tr("Regular","常规"),tr("Medium","加粗")],t.font)}
        <Row><View style={{flex:1}}/>
          <Button label={tr("Reset styles","恢复主题样式")} disabled={!!t.preview} style={{...unit,width:158}} onPress={()=>change(4,0)}/>
        </Row>
      </View>
    </Scroll>
  </View>;
}

const draft=signal(scaleEnabled?call("dpi"):3111);
const feedback=signal("");
export function Display({onClose,prefs}){
  const code=draft(),width=geometry();
  function update(place,n){
    const next=draft();
    draft.set(next+(n-Math.floor(next/place)%10)*place);
    feedback.set("");
  }
  function save(){
    feedback.set(call("dpi-save",String(draft()))?tr("Saved for next login","已保存，下次登录生效"):tr("Could not save","保存失败"));
  }
  const toggle=(place,label)=><Choices title={label} items={[tr("Off","关"),tr("On","开")]}
    current={Math.floor(code/place)%10} select={i=>update(place,i)}/>;
  const resolution=prefs?.width>0&&prefs.height>0?prefs.width+" × "+prefs.height:tr("Unavailable","不可用");
  return <View style={{flex:1,padding:width<360?8:16,gap:12,backgroundColor:colors().bg}}>
    <Header title={tr("Display and fonts","显示与字体")} onClose={onClose}>
      <Button label={tr("Defaults","默认值")} disabled={!scaleEnabled} style={{...unit,width:96}}
        onPress={()=>{draft.set(3111);feedback.set("");}}/>
      <Button label={tr("Save","保存")} disabled={!scaleEnabled} primary style={{...unit,width:84}} onPress={save}/>
    </Header>
    <Scroll key="display" touchScroll style={{flex:1}}>
      <View style={{gap:14,paddingBottom:12}}>
        <Row style={{padding:14,borderRadius:colors().radius,backgroundColor:colors().panel}}>
          <Label text={tr("Resolution","分辨率")} style={{flex:1}}/>
          <Label text={resolution} style={{color:colors().accent}}/>
        </Row>
        {scaleEnabled?<View style={{gap:12}}>
          <Choices title={tr("Scale","缩放")} items={["100%","150%","200%"]}
            current={Math.floor(code/1000)-1} select={i=>update(1000,i+1)}/>
          <Choices title={tr("Text size","字号")} items={["90%","100%","110%","120%","130%"]}
            current={Math.floor(code/100)%10} select={i=>update(100,i)}/>
          {toggle(10,tr("Touch targets","触控优化"))}
          {toggle(1,tr("Large controls","大窗口按钮"))}
          <Label text={tr("Aa   EwokOS   中文   0123","Aa   EwokOS   中文   0123")}
            size={Math.round(18*(90+Math.floor(code/100)%10*10)/(globalThis.p12Font||100))}/>
        </View>:<Label text={tr("Scaling is unavailable","无法使用缩放")}/>}
        <Label muted text={feedback()||tr("Changes apply on the next Wayland login","更改将在下次登录 Wayland 时生效")}/>
      </View>
    </Scroll>
  </View>;
}
