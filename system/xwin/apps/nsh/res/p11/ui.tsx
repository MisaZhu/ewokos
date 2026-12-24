import { View, Text, Input, signal, windowSize } from "nsh";

// TSX measures in dp. P12 resolves lengths and fonts before native layout,
// so component styles must not multiply dimensions by screen density.
const high=!!globalThis.p12Active, touch=!!globalThis.p12Touch;
const light = {
  bg:"#f2f5fa", panel:"#ffffff", ink:"#172942", muted:"#4d6079",
  border:"#d4ddea", accent:"#205fb9", danger:"#ad3042"
};
const night = {
  bg:"#111e31", panel:"#1d3049", ink:"#f0f5ff", muted:"#b3c5db",
  border:"#39516c", accent:"#2767c0", danger:"#b7384e"
};
const dark = signal(!!globalThis.p11Dark);
globalThis.p11ThemeChanged = value => dark.set(!!value);
export function colors() {
  const t=globalThis.p16Theme?.();
  const fallback=dark()?night:light;
  if(!t)return {...fallback,gap:8,radius:9,on_accent:"#ffffff",font:0};
  return {...t,panel:t.surface,danger:t.dark?night.danger:light.danger};
}
export const tr = (en:string,zh:string) => globalThis.p11Chinese ? zh : en;

export function Label({text,size=high?16:15,muted=false,style={}}) {
  const c=colors();
  return <Text style={{fontSize:size,fontWeight:c.font?"bold":"normal",color:muted?c.muted:c.ink,...style}}>{text}</Text>;
}
export function Row({children,style={}}) {
  return <View style={{flexDirection:"row",alignItems:"center",gap:Math.min(8,colors().gap),...style}}>{children}</View>;
}
export function Card({children,style={}}) {
  return <View class="transition-colors duration-150" style={{padding:12,borderRadius:colors().radius,
    backgroundColor:colors().panel,gap:colors().gap,...style}}>{children}</View>;
}
export function Page({title,children,style={},compactBelow=320}) {
  const narrow=signal(false),short=windowSize().height<compactBelow;
  return <View onLayout={e=>{const small=e.bounds.size.width<420;if(small!==narrow())narrow.set(small);}}
    style={{flex:1,padding:short||narrow()?8:12,gap:short?5:Math.min(10,colors().gap),backgroundColor:colors().bg,...style}}>
    {!short&&<Label key="page-title" size={narrow()?18:22} text={title}/>}
    {children}
  </View>;
}
export function Button({label,onPress,primary=false,danger=false,disabled=false,style={}}) {
  const c=colors();
  const color=disabled?c.muted:danger?"#ffffff":primary?c.on_accent:c.ink;
  const backgroundColor=disabled?c.bg:danger?c.danger:primary?c.accent:c.panel;
  return <View accessibilityLabel={label} onPress={disabled?undefined:onPress}
    class="transition-colors duration-150"
    style={{height:touch?44:40,minWidth:touch?44:0,paddingHorizontal:12,borderRadius:c.radius,alignItems:"center",
      justifyContent:"center",backgroundColor,...style}}>
    <Text style={{fontSize:high?16:15,fontWeight:"bold",numberOfLines:1,color}}>{label}</Text>
  </View>;
}
export function Field({style={},...props}) {
  const c=colors();
  return <Input {...props} style={{height:touch?48:40,fontSize:16,borderRadius:c.radius,
    fontWeight:c.font?"bold":"normal",placeholderColor:c.muted,
    focusColor:c.focus,cursorColor:c.focus,selectionColor:c.selection,selectionInk:c.on_accent,
    backgroundColor:c.panel,color:c.ink,borderWidth:1,borderColor:c.border,padding:8,...style}}/>;
}

// A single touch-sized toolbar stays visible even on short quarter tiles.
// Keep commands in their original order and page at the current font size.
export function Toolbar({children}) {
  const page=signal(0);
  const items=Array.isArray(children)?children:[children];
  const width=windowSize().width-24;
  const font=(globalThis.p12Font||100)/100;
  const cell=Math.ceil(24+68*font);
  if(width>=(cell+8)*items.length-8)return <Row>{items}</Row>;
  const count=Math.max(1,Math.floor((width-52)/(cell+8)));
  const pages=Math.ceil(items.length/count),i=page()%pages;
  return <Row>
    {items.slice(i*count,(i+1)*count)}
    <View style={{flex:1}}/>
    <Button label="•••" primary onPress={()=>page.set((i+1)%pages)} style={{width:48,paddingHorizontal:0}}/>
  </Row>;
}
