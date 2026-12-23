import { View, Text, Input, signal } from "nsh";

// The compositor scales logical pixels and input together. Use flex tracks
// and actual layout width instead of scaling a second time in applications.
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
export const colors = () => dark() ? night : light;
export const tr = (en:string,zh:string) => globalThis.p11Chinese ? zh : en;

export function Label({text,size=high?16:15,muted=false,style={}}) {
  const c=colors();
  return <Text style={{fontSize:size,color:muted?c.muted:c.ink,...style}}>{text}</Text>;
}
export function Row({children,style={}}) {
  return <View style={{flexDirection:"row",alignItems:"center",gap:8,...style}}>{children}</View>;
}
export function Card({children,style={}}) {
  return <View class="transition-colors duration-150" style={{padding:12,borderRadius:12,
    backgroundColor:colors().panel,gap:8,...style}}>{children}</View>;
}
export function Page({title,children,style={}}) {
  const narrow=signal(false);
  return <View onLayout={e=>{const small=e.bounds.size.width<420;if(small!==narrow())narrow.set(small);}}
    style={{flex:1,padding:narrow()?8:12,gap:8,backgroundColor:colors().bg,...style}}>
    <Label size={narrow()?18:22} text={title}/>
    {children}
  </View>;
}
export function Button({label,onPress,primary=false,danger=false,disabled=false,style={}}) {
  const c=colors();
  const color=disabled?c.muted:primary||danger?"#ffffff":c.ink;
  const backgroundColor=disabled?c.border:danger?c.danger:primary?c.accent:c.panel;
  return <View accessibilityLabel={label} onPress={disabled?undefined:onPress}
    class="transition-colors duration-150"
    style={{height:touch?44:40,minWidth:touch?44:0,paddingHorizontal:12,borderRadius:9,alignItems:"center",
      justifyContent:"center",backgroundColor,...style}}>
    <Text style={{fontSize:high?16:15,fontWeight:"bold",numberOfLines:1,color}}>{label}</Text>
  </View>;
}
export function Field({style={},...props}) {
  const c=colors();
  return <Input {...props} style={{height:touch?48:40,fontSize:16,borderRadius:8,
    backgroundColor:c.panel,color:c.ink,borderWidth:1,borderColor:c.border,padding:8,...style}}/>;
}
