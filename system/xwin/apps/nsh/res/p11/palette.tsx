import { mount, signal, View, windowSize } from "nsh";
import { Window } from "nsh/desktop";
import { Page, Button, IconButton, Label, Row, colors, tr } from "@ewok/ui";

const swatches = [
  ["E24555","ED8538","F8C44F","62B176","428DED","9362DB"],
  ["C32042","D75A17","E89E27","229761","275BD4","6B44CC"],
  ["8C1648","AA3406","BE6815","08674B","173C96","462B85"],
  ["131923","324158","727E91","ABB5C4","D4DAE2","F8FAFC"]
];
const selection=signal(-1), copied=signal(""),theme=signal(false);
function preview(hex){
  const v=[0,2,4].map(i=>{
    const channel=parseInt(hex.slice(i,i+2),16)/255;
    return channel<=.04045?channel/12.92:((channel+.055)/1.055)**2.4;
  });
  const l=.2126*v[0]+.7152*v[1]+.0722*v[2]+.05;
  return l/.05>=1.05/l?"#000000":"#ffffff";
}
function App() {
  const c=colors(),{height}=windowSize();
  const base=[c.accent,c.focus,c.selection,c.ink,c.muted,c.border].map(color=>
    (typeof color==="number"?(color&0xffffff).toString(16).padStart(6,"0"):color.slice(-6)).toUpperCase());
  const rows=theme()?[base,...swatches.slice(1)]:swatches;
  // Different roles can share the same colour. Select a single swatch by
  // position and only show the check while its value is still the one sent.
  const colorAt=index=>rows[Math.floor(index/6)][index%6];
  const selected=Math.max(0,selection()),current=colorAt(selected),ink=preview(current);
  function pick(index){
    const hex=colorAt(index);
    selection.set(index);
    copied.set(p11Service("#"+hex)?hex:"");
  }
  const compact=height<284,pad=compact?6:10,gap=compact?4:6;
  const tile=Math.max(22,Math.floor((height-2*pad-44-4*gap)/4));
  function key({key}){
    if(/^[1-6]$/.test(key))pick(Number(key)-1);
    if(key==="t"){theme.set(!theme());selection.set(-1);}
    if(key==="c")pick(selected);
  }
  return <Page title={tr("Palette","调色板")} style={{padding:pad,gap}}>
    <View style={{flexDirection:"row",alignItems:"center",height:44,gap:6}} onKeyDown={key}>
      <Button label={"#"+current} onPress={()=>pick(selected)} style={{flex:1,height:44,backgroundColor:"#"+current,borderColor:c.border,paddingHorizontal:6}}>
        <Label text={"#"+current} size={16} style={{color:ink,fontWeight:"bold"}}/>
      </Button>
      <Button label={tr("Theme","主题色")} primary={theme()} style={{height:44,paddingHorizontal:10}} onPress={()=>{theme.set(!theme());selection.set(-1);}}/>
      <IconButton icon={selection()>=0&&copied()===current?"check":"copy"} label={tr("Copy","复制")} style={{width:44,height:44}} onPress={()=>pick(selected)}/>
    </View>
    {rows.map((row,n)=><Row key={n} style={{gap}}>
      {row.map((color,i)=><Button key={i} label={"#"+color} onPress={()=>pick(n*6+i)}
        style={{flex:1,minWidth:1,height:tile,backgroundColor:"#"+color,paddingHorizontal:0,borderWidth:1,borderColor:c.border}}>
        {selection()===n*6+i?<View style={{height:12,width:12,borderRadius:6,borderWidth:3,borderColor:preview(color),pointerEvents:"none"}}/>:false}
      </Button>)}
    </Row>)}
    {selection()>=0&&!copied()&&<View style={{position:"absolute",bottom:8,left:8,right:8,backgroundColor:c.panel,padding:8,pointerEvents:"none"}}>
      <Label text={tr("Copy failed","复制失败")}/>
    </View>}
  </Page>;
}
mount(() => <Window id="main" renderer="nsh-xwin">{App}</Window>);
