import {Button, ScrollView, Storage, Text, View, signal} from "nsh";
import {Switch} from "nsh/base";
import {Icon} from "./Icons";

type Device = {address:string; name:string; connected:boolean; paired:boolean};
type AccessPoint = {ssid:string; bssid?:string; auth?:string; rssi?:number; channel?:number};
const knownKey="settings.knownNetworks";
function request(id:string, command?:string) {
  try { return (globalThis as any).nativeSettings(id,command??""); }
  catch { return null; }
}
function json(id:string,command:string) {
  try { return JSON.parse(request(id,command)); }
  catch { return null; }
}
function devices(raw:string):Device[] {
  const found:Device[]=[];
  for(const line of raw.split("\n")) {
    const match=/^\d+: device ((?:[\da-f]{2}:){5}[\da-f]{2}) (.+?) name=(.*)$/i.exec(line);
    if(!match)continue;
    const [,address,info,name]=match;
    found.push({address,name:name && name!=="-"?name:address,
      connected:info.includes("connected=1"),paired:info.includes("paired=1")});
  }
  return found;
}
function snapshot(id:string) {
  if(id==="wifi") {
    const state=json(id,"state");
    const list=state?json(id,"list"):null;
    return {state,aps:Array.isArray(list)?list.filter(ap=>typeof ap?.ssid==="string"):[]};
  }
  if(id==="bluetooth") {
    const state=request(id,"state")||"";
    const powered=state.includes("powered=1");
    return {available:state.includes("powered="),powered,ready:state.includes("ready=1"),
      scanning:state.includes("scanning=1"),devices:powered?devices(request(id,"devices")||""):[]};
  }
  if(id==="network")return json(id,"ip");
  return request(id);
}

export function createPages(navigate:(id:string)=>void) {
  const known=signal<string[]>([]), auto=signal(true), detail=signal(""), error=signal("");
  const connectionOpen=signal(false);
  // NSH replays component bodies. Keep the current device and sample in
  // the same hook slot so the interval always polls the visible page.
  const cache=signal({id:"",value:null as any,scroll:null as any,stamp:""})();
  const revision=signal(0);
  if(!cache.id) {
    Storage.getItem(knownKey).then((raw:string)=>{
      if(!raw)return;
      try {
        const entries=JSON.parse(raw);
        if(Array.isArray(entries))known.set(entries.filter(n=>typeof n==="string").slice(0,64));
      } catch {}
    });
  }
  function refresh() {
    const value=snapshot(cache.id);
    const stamp=JSON.stringify(value);
    if(stamp===cache.stamp)return;
    cache.value=value;
    cache.stamp=stamp;
    revision.update(n=>n+1);
  }
  setInterval(()=>{if(auto() && cache.id)refresh();},3000);
  return function renderPage(id:string,width:number,height:number,scale:number) {
    if(cache.id!==id) {
      cache.scroll?.scrollTo({y:0});
      cache.id=id;
      connectionOpen.set(false);
      cache.value=snapshot(id);
      cache.stamp=JSON.stringify(cache.value);
      detail.set("");
      error.set("");
    }
    revision();
    const data=cache.value;
    const px=(n:number)=>Math.round(n*scale);
    const W=Math.floor(width/scale), margin=W<420?12:20, w=W-margin*2;
    const box=(x:number,y:number,width:number,h:number)=>({
      position:"absolute",left:px(x),top:px(y),width:px(Math.max(1,width)),height:px(h)});
    const rowCenter=41/2, heroCenter=65/2, statusCenter=88;
    // NSH starts Text two physical pixels below its frame. Settings
    // centers the actual glyphs inside the following font-size box.
    function label(value:any,x:number,center:number,width:number,size=14,cls="text-[#29292d]",align="left") {
      return <Text class={cls} style={{...box(x,0,width,size+7),top:Math.round(center*scale-px(size)/2)-2,fontSize:px(size),textAlign:align,
        numberOfLines:1}}>{String(value??"Unavailable")}</Text>;
    }
    function icon(name:string,x:number,center:number,size:number) {
      return <View style={box(x,center-size/2,size,size)}><Icon id={name} size={px(size)}/></View>;
    }
    const dim="text-[#74747a]";
    function action(title:string,fn:()=>void,x:number,center:number,size:number) {
      return <Button class="bg-[#e7e7e9] hover:bg-[#dcdce0] active:bg-[#cfcfd4]"
        style={{...box(x,center-13,size,26),borderRadius:px(6)}} onPress={fn}>
        {label(title,0,13,size,13,"text-[#27272a]","center")}
      </Button>;
    }
    function run(command:string) {
      const reply=request(id,command);
      const failed=reply==null || reply===false || /fail|error|busy|usage:|not_ready|unknown/i.test(String(reply));
      error.set(failed?"Request failed. Try again.":"");
      // Driver acknowledgements precede discovery and pairing results.
      // Even with periodic updates disabled, sample the in-flight request.
      if(!failed && !auto() && command!=="manage" && command!=="monitor") {
        for(const delay of [1000,5000,11000])setTimeout(()=>{if(cache.id===id)refresh();},delay);
      }
      refresh();
    }
    function toggle(key:string) {detail.set(detail()===key?"":key);}
    const content:any[]=[];
    let y=6;
    function heading(title:string,button?:string,fn?:()=>void) {
      y+=15;
      content.push(label(title,margin+10,y+13,w-106,14,"font-bold text-[#28282c]"));
      if(button && fn)content.push(action(button,fn,margin+w-84,y+13,82));
      y+=35;
    }
    function card(rows:any[],rowHeight=41) {
      if(!rows.length)return;
      const h=rows.length*rowHeight;
      content.push(<View class="bg-[#f6f6f7]" style={{...box(margin,y,w,h),borderRadius:px(12)}}>
        {rows.map((row,i)=><View style={box(0,i*rowHeight,w,rowHeight)}>
          {i>0 && <View class="bg-[#e7e7e9]" style={box(11,0,w-22,1)}/>}
          {row}
        </View>)}
      </View>);
      y+=h+9;
    }
    const info=(name:string,value:any)=><>
      {label(name,12,rowCenter,w*.42-12)}
      {label(value,w*.42,rowCenter,w*.58-12,13,dim,"right")}
    </>;
    function jump(key:string,title:string) {
      return <Button class="hover:bg-[#ededf0] active:bg-[#dfdfe3]" style={box(0,0,w,41)}
        onPress={()=>navigate(key)}>
        {icon(key,12,rowCenter,23)}{label(title,46,rowCenter,w-78)}{icon("next",w-26,rowCenter,15)}
      </Button>;
    }
    const control=(checked:boolean,fn:()=>void,center:number)=>
      <Switch checked={checked} onChange={fn} style={box(w-56,center-11,44,22)}
        trackStyle={{width:px(44),height:px(22),padding:px(2)}}/>;
    function hero(title:string,subtitle:string,status:string,ok:boolean,button?:any,extra?:any) {
      card([<>
        {icon(id,12,heroCenter,30)}
        {label(title,53,heroCenter-10,w-153,16,"font-semibold text-[#242426]")}
        {label(subtitle,53,heroCenter+11,w-152,13,dim)}
        {button}
        <View class="bg-[#e7e7e9]" style={box(11,65,w-22,1)}/>
        <View class={ok?"bg-[#34c759]":"bg-[#aeaeb3]"} style={{...box(14,statusCenter-5,10,10),borderRadius:px(5)}}/>
        {label(status,32,statusCenter,w-(extra?145:43),14,dim)}
        {extra}
      </>],111);
      if(error()) {
        content.push(label(error(),margin+10,y+12,w-20,13,"text-red-600"));
        y+=24;
      }
    }
    const retry=()=>{error.set("");refresh();};
    const refreshButton=()=>action("Refresh",retry,w-91,heroCenter,79);
    if(id==="wifi") {
      const state=data.state, connected=state?.state==="connected";
      const current=connected?state.ssid:"";
      hero("Wi-Fi",w<410?"Choose a network.":"Choose a wireless network to join.",
        connected?"Connected"+(current?" to "+current:""):state?String(state.state).replace(/_/g," "):"No Wi-Fi adapter detected",
        connected,state?action("Scan",()=>run("scan"),w-79,heroCenter,67):refreshButton(),
        state?action(connected?(connectionOpen()?"Hide":"Details..."):"Join...",
          ()=>connected?connectionOpen.set(!connectionOpen()):run("manage"),w-92,statusCenter,80):undefined);
      if(connected) {
        if(connectionOpen())card([
          info("Network Name",current||"Hidden Network"),info("Security",state.auth||"Unknown"),
          info("Signal",state.rssi?state.rssi+" dBm":"Unknown"),info("Channel",state.channel||"Unknown"),
          info("Access Point",state.bssid||"Unknown"),info("IP Address",state.ip||"Unavailable")
        ]);
        content.push(action("Join...",()=>run("manage"),margin+w-80,y+13,80));
        y+=31;
      }
      const aps:AccessPoint[]=data.aps;
      const saved=known();
      function networkRow(ap:AccessPoint,visible:boolean) {
        const key=ap.bssid||ap.ssid;
        const active=current && ap.ssid===current && (!ap.bssid || !state.bssid || ap.bssid===state.bssid);
        return <Button class="hover:bg-[#ededf0] active:bg-[#dfdfe3]" style={box(0,0,w,41)} onPress={()=>toggle(key)}>
          {active && icon("check",11,rowCenter,16)}
          {label(ap.ssid||"Hidden Network",32,rowCenter,w-134)}
          {ap.auth && ap.auth.toLowerCase()!=="open" && icon("lock",w-83,rowCenter,14)}
          {visible && icon("signal",w-59,rowCenter,19)}
          {icon("more",w-30,rowCenter,19)}
        </Button>;
      }
      function group(title:string,entries:AccessPoint[],empty:string,isKnown:boolean) {
        heading(title);
        const rows:any[]=[];
        for(const ap of entries) {
          const visible=aps.includes(ap);
          rows.push(networkRow(ap,visible));
          if(detail()!==(ap.bssid||ap.ssid) || !detail())continue;
          const summary=visible?[ap.auth,ap.channel?"Ch "+ap.channel:"",ap.rssi?ap.rssi+" dBm":""].filter(Boolean).join("  "):"Out of range";
          rows.push(<>
            {label(summary,13,rowCenter,w-128,12,dim)}
            {ap.ssid && action(isKnown?"Remove":"Remember",()=>{
              const next=isKnown?saved.filter(n=>n!==ap.ssid):[ap.ssid,...saved].slice(0,64);
              Storage.setItem(knownKey,JSON.stringify(next)).then(()=>{known.set(next);detail.set("");})
                .catch(()=>error.set("Could not save networks."));
            },w-109,rowCenter,97)}
          </>);
        }
        card(rows.length?rows:[label(empty,14,rowCenter,w-28,13,dim)]);
      }
      group("Remembered Networks",saved.map(ssid=>aps.find(ap=>ap.ssid===ssid)||{ssid}),"No remembered networks",true);
      group("Other Networks",aps.filter(ap=>!saved.includes(ap.ssid)),state?"No nearby networks found":"Wi-Fi is unavailable",false);
      heading("Connection");
      card([jump("network","Network Details")]);
    } else if(id==="bluetooth") {
      const {available,powered,ready,scanning}=data;
      hero("Bluetooth",w<430?"Connect a device.":"Connect a keyboard, mouse or headset.",
        !available?"No Bluetooth adapter detected":!powered?"Off":!ready?"Starting...":scanning?"Searching...":"On",
        ready && powered,available?control(powered,()=>run(powered?"close":"open"),heroCenter):refreshButton());
      for(const paired of [true,false]) {
        heading(paired?"My Devices":"Nearby Devices",!paired && ready?(scanning?"Stop":"Scan"):undefined,
          ()=>run(scanning?"stop":"scan"));
        const rows:any[]=[];
        for(const d of data.devices as Device[]) {
          if(d.paired!==paired)continue;
          rows.push(<Button style={box(0,0,w,41)} onPress={()=>toggle(d.address)} class="hover:bg-[#ededf0]">
            {label(d.name,13,rowCenter,w-144)}
            {label(d.connected?"Connected":paired?"Paired":"Available",w-125,rowCenter,87,13,d.connected?"text-green-700":dim,"right")}
            {icon("more",w-30,rowCenter,19)}
          </Button>);
          if(detail()===d.address) {
            rows.push(info("Address",d.address));
            rows.push(<>
              {action(paired?"Unpair":"Pair",()=>run((paired?"unpair ":"pair ")+d.address),w-203,rowCenter,86)}
              {action(d.connected?"Disconnect":"Connect",()=>run((d.connected?"disconnect ":"connect ")+d.address),w-108,rowCenter,96)}
            </>);
          }
        }
        card(rows.length?rows:[label(paired?"No paired devices":"No nearby devices",14,rowCenter,w-28,13,dim)]);
      }
    } else if(id==="network") {
      const interfaces=Array.isArray(data)?data.filter(n=>n && n.ip):[];
      const online=interfaces.some(n=>n.ip!=="0.0.0.0" && !n.ip.startsWith("127."));
      hero("Network",w<430?"View IP addresses.":"View addresses and connection details.",
        online?"IP address assigned":data?"No active connection":"Network service unavailable",online,refreshButton());
      interfaces.forEach((n,index)=>{
        heading(n.ip.startsWith("127.")?"Loopback":"Interface "+(index+1));
        card([info("IP Address",n.ip),info("Subnet Mask",n.netmask),info("Router",n.gateway),
          info("Broadcast",n.broadcast),info("MAC Address",n.mac)]);
      });
      heading("Wireless");
      card([jump("wifi","Wi-Fi"),jump("bluetooth","Bluetooth")]);
    } else if(id==="battery") {
      const valid=Number.isFinite(data?.percent) && data.percent>=0 && data.percent<=100;
      hero("Battery",w<430?"Check charge level.":"Check battery level and charging status.",
        valid?(data.charging?"Charging":"Not charging"):"Battery data unavailable",valid,refreshButton());
      heading("Battery Level");
      card([<>
        {label(valid?data.percent+"%":"Unavailable",14,23,w-28,16,"font-semibold text-[#27272a]")}
        <View class="bg-[#dedee1]" style={{...box(14,45,w-28,12),borderRadius:px(6)}}>
          {valid && data.percent>0 && <View class={data.percent<=20?"bg-red-500":"bg-[#34c759]"}
            style={{...box(0,0,(w-28)*data.percent/100,12),borderRadius:px(6)}}/>}
        </View>
      </>],74);
    } else if(id==="general") {
      hero("EwokOS",w<430?"System information.":"System information and performance.",data?.machine||"System data unavailable",!!data,
        refreshButton(),action("Processes",()=>run("monitor"),w-102,statusCenter,90));
      heading("About");
      const t=data?.uptime;
      card([info("Architecture",data?.arch),info("CPU Cores",data?.cores),
        info("Memory",data?.memory?Math.round(data.memory/1048576)+" MB":null),
        info("Uptime",t!=null?Math.floor(t/3600)+"h "+Math.floor(t/60)%60+"m "+Math.floor(t%60)+"s":null)]);
      heading("Hardware");
      card([jump("network","Network"),jump("battery","Battery")]);
    }
    const refreshRows=[<>{label("Refresh automatically",13,rowCenter,w-84)}{control(auto(),()=>auto.set(!auto()),rowCenter)}</>];
    if(!auto() && (id==="wifi" || id==="bluetooth"))refreshRows.push(<>
      {label("Device status",13,rowCenter,w-112)}{action("Refresh",retry,w-91,rowCenter,79)}
    </>);
    card(refreshRows);
    return <ScrollView touchScroll={true} style={{width,height}} ref={(ref:any)=>cache.scroll=ref}>
      <View style={box(0,0,W,y+18)}>{content}</View>
    </ScrollView>;
  };
}
