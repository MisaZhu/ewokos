import { Button, Input, ScrollView, Text, View, mount, signal, windowSize } from "nsh";
import { Window, currentWindow } from "nsh/desktop";
import { Icon } from "./Icons";
import { createPages } from "./Pages";

const groups = [
  [["account","EwokOS Account"],["family","Family"]],
  [["wifi","Wi-Fi"],["bluetooth","Bluetooth"],["network","Network"],["vpn","VPN"],["battery","Battery"]],
  [["general","General"],["access","Accessibility"],["appearance","Appearance"],["dock","Desktop & Dock"],
    ["display","Displays"],["menu","Menu Bar"],["siri","Siri"],["spotlight","Spotlight"],["wallpaper","Wallpaper"]],
  [["notifications","Notifications"],["sound","Sound"],["focus","Focus"],["screen","Screen Time"]],
  [["screenlock","Lock Screen"],["privacy","Privacy & Security"],["touch","Touch ID & Password"],["users","Users & Groups"]]
];
const titles = Object.fromEntries(groups.flat());
const enabled = new Set(["wifi","bluetooth","network","battery","general"]);
const normalize = (s:string)=>s.toLowerCase().replace(/[\s-]/g,"");
let titled=false;
function App() {
  if(!titled) {
    currentWindow()?.set({title:"System Settings"});
    titled=true;
  }
  const query=signal(""), menu=signal(false);
  const history=signal(["wifi"]), index=signal(0);
  const current=history()[index()];
  const size=windowSize();
  const scale=Math.min(Math.max(1,Number((globalThis as any).nativeDisplayScale)||1),
    Math.max(1,Math.min(size.width/580,size.height/380)));
  const px=(n:number)=>Math.round(n*scale);
  const W=Math.floor(size.width/scale), H=Math.floor(size.height/scale);
  const compact=W<570, showSide=!compact || menu();
  const side=compact?W:Math.max(197,Math.min(234,Math.round(W*.296)));
  const left=compact?0:side, width=W-left, head=H<440?46:58;
  const at=(x:number,y:number,w:number,h:number)=>({
    position:"absolute",left:px(x),top:px(y),width:px(w),height:px(h)});
  // NSH Text draws a fontSize-high line two physical pixels below its origin.
  function centeredText(x:number,w:number,h:number,font:number) {
    const fontSize=px(font);
    return {...at(x,0,w,font+7),top:Math.round((px(h)-fontSize)/2)-2,
      fontSize,numberOfLines:1};
  }
  function navigate(id:string) {
    if(!enabled.has(id))return;
    menu.set(false);
    if(current===id)return;
    const list=history().slice(0,index()+1).concat(id).slice(-64);
    history.set(list);
    index.set(list.length-1);
  }
  const renderPage=createPages(navigate);

  function glyph(id:string,x:number,y:number,n:number,color?:string) {
    return <View style={at(x,y,n,n)}><Icon id={id} size={px(n)} color={color}/></View>;
  }
  function sidebar() {
    const q=normalize(query()), rows=[];
    let top=0;
    for(const group of groups) {
      for(const [id,title] of group) {
        if(!normalize(title).includes(q))continue;
        const selected=current===id, active=enabled.has(id);
        const account=id==="account", h=account?47:34, icon=account?32:21;
        const x=account?49:38;
        const Row=active?Button:View;
        rows.push(<Row key={id} onPress={active?()=>navigate(id):undefined}
          class={selected?"bg-[#0576ed]":active?"hover:bg-[#dfdfe4] active:bg-[#d2d2da]":""}
          style={{...at(9,top,side-19,h),borderRadius:px(9)}}>
          {glyph(id,9,(h-icon)/2,icon)}
          <Text class={selected?"text-white font-bold":"text-[#202025]"}
            style={centeredText(x,side-24-x,h,side<220?13:14)}>{title}</Text>
        </Row>);
        top+=h;
      }
      if(!q)top+=12;
    }
    const sw=side-23;
    return <View class="bg-[#ededf0]" style={at(0,0,side,H)}>
      <View class="bg-[#d6d6da]" style={at(side-1,0,1,H)}/>
      <View class="bg-[#f9f9fb] border border-[#cdced4] rounded-full" style={at(11,(head-31)/2,sw,31)}>
        {glyph("search",9,7,17,"#81818a")}
        <Input value={query()} placeholder="Search" onChange={(v:string)=>query.set(v)}
          style={{...at(32,0.5,sw-63,30),fontSize:px(14),placeholderColor:"#83838b",color:"#202025"}}/>
        {query() && <Button onPress={()=>query.set("")} style={at(sw-31,0,29,30)}>
          <Text class="text-center text-[#65656c]" style={centeredText(0,27,31,17)}>×</Text>
        </Button>}
      </View>
      <ScrollView touchScroll={true} style={at(0,head,side-1,H-head)}>
        {rows}
        {!rows.length && <Text class="text-center text-[#66666c]" style={{...at(0,15,side,24),fontSize:px(14)}}>No results</Text>}
      </ScrollView>
    </View>;
  }
  function arrow(delta:number) {
    const to=index()+delta, ok=to>=0 && to<history().length;
    return <Button disabled={!ok} onPress={()=>{if(ok)index.set(to);}}
      class="rounded-full hover:bg-[#e9e9ee]" style={at(delta<0?0:36,0,35,34)}>
      {glyph(delta<0?"back":"next",8,8.5,19,ok?"#25252a":"#aeafb4")}
    </Button>;
  }
  const nav=compact?55:17;
  return <View class="bg-white" style={{flex:1}}>
    {showSide && sidebar()}
    {(!compact || !menu()) && <View style={at(left,0,width,H)}>
      {compact && <Button onPress={()=>menu.set(true)} style={at(6,(head-36)/2,42,36)}>
        {glyph("menu",9,6,24)}
      </Button>}
      <View class="bg-[#fafafa] border border-[#dedee2] rounded-full" style={at(nav,(head-36)/2,73,36)}>
        {arrow(-1)}
        <View class="bg-[#d2d2d7]" style={at(35,8,1,20)}/>
        {arrow(1)}
      </View>
      <Text class="font-bold text-[#37373c]" style={centeredText(nav+87,width-nav-93,head,17)}>{titles[current]}</Text>
      <View style={at(0,head,width,H-head)}>
        {renderPage(current,px(width),px(H-head),scale)}
      </View>
    </View>}
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
