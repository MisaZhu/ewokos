import { Button, Canvas, Input, List, Path2D, ScrollView, Text, View, mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";

type Counters = {readBytes?:number;writeBytes?:number;rxBytes?:number;txBytes?:number};
type Proc = Counters & {
  pid:number; ppid:number; uid:number; uuid:string; name:string; cmd:string;
  user:string; state:string; cpu:number; memory:number; shm:number; threads:number;
  core:number; priority:number; start:number; canQuit:boolean;
  elapsed:number; sampled:number; average:number;
};
type Snapshot = Counters & {
  sharedMemory:number;
  cpu:number; system:number; user:number; cores:number[]; uid:number; self:number;
  uptime:number; memUsed:number; memTotal:number; kernelMemory:number; arch:string;
  processes:Proc[]; battery?:{percent:number;charging:boolean};
  mounts?:{path:string;pid:number;driver:string;readLocks?:number;writeLocks?:number;ioBytes?:number}[];
  interfaces?:{ip:string;mac:string;gateway:string}[];
};
const host=globalThis as any;
const tabs=["CPU","Memory","Energy","Disk","Network"];
const filters=["All Processes","My Processes","System Processes","Active Processes"];
const modern=!!host.nativeWayland;
const zh:Record<string,string>={
  Memory:"内存",Energy:"能耗",Disk:"磁盘",Network:"网络",Search:"搜索",Info:"详情",More:"更多",
  "All Processes":"所有进程","My Processes":"我的进程","System Processes":"系统进程","Active Processes":"活动进程",
  "Process Name":"进程名称",Shared:"共享","CPU Share":"CPU 占比","Avg. CPU %":"平均 CPU",
  Read:"读取",Written:"写入",Mounts:"挂载点",Driver:"驱动",Received:"接收",Sent:"发送",
  "CPU Time*":"CPU 时间*",Threads:"线程",Core:"核心",Priority:"优先级",State:"状态",User:"用户",
  System:"系统",Idle:"空闲",Processes:"进程","CPU LOAD":"CPU 负载","* Sampled CPU time":"* 采样时间",
  "MEMORY USED":"内存使用","Physical RAM":"物理内存",Used:"已用",Free:"可用",Kernel:"内核",
  "AVG. CPU LOAD":"平均负载",Battery:"电池",Unavailable:"不可用",Charging:"充电",Yes:"是",No:"否",
  "CPU Load":"CPU 负载","Moving Avg":"移动平均",Active:"活跃","DISK I/O":"磁盘 I/O","NETWORK I/O":"网络 I/O",
  Drivers:"驱动",Root:"根目录","Process I/O":"进程 I/O",Gateway:"网关",Interfaces:"接口",Traffic:"流量",
  Resume:"继续",Pause:"暂停",Paused:"已暂停","Refresh Now":"立即刷新",Cancel:"取消","Quit…":"退出…",
  "Update failed":"刷新失败","Activity Monitor":"活动监视器","PID / Parent":"PID / 父进程",
  "CPU Time (sampled)":"CPU 时间（采样）","Threads / Core":"线程 / 核心","Shared Memory":"共享内存",
  Architecture:"架构",Age:"运行时间",Done:"完成","Force Quit Process?":"强制退出进程？",
  "Unable to quit process":"进程退出失败","Process ended":"进程已结束","Force Quit":"强制退出",
  "The process is no longer available.":"进程已不存在。","Unsaved changes may be lost.":"未保存的更改可能丢失。",
  "Process information unavailable":"无法读取进程信息","No matching processes":"没有匹配的进程"
};
const tr=(label:string)=>host.p11Chinese && Object.hasOwnProperty.call(zh,label)?zh[label]:label;
const id=(p:Proc)=>p.pid+"/"+p.uuid;
const percent=(n:number)=>Number.isFinite(n)?n.toFixed(2)+"%":"—";
function bytes(n:number) {
  if(!Number.isFinite(n)||n<0)return "—";
  let i=0;
  while(n>=1024 && i<4){n/=1024;i++;}
  return n.toFixed(!i||n>=100?0:i===3?2:1)+" "+["B","KB","MB","GB","TB"][i];
}
function duration(seconds:number) {
  if(!(seconds>=0))return "—";
  const t=Math.floor(seconds*100), pad=(v:number)=>String(Math.floor(v)).padStart(2,"0");
  return (t>=360000?Math.floor(t/360000)+":":"")+pad(t/6000%60)+":"+pad(t/100%60)+"."+pad(t%100);
}
const ring="M22 12 C22 17.5 17.5 22 12 22 C6.5 22 2 17.5 2 12 C2 6.5 6.5 2 12 2 C17.5 2 22 6.5 22 12 Z";
const paths={
  stop:"M8 2 L16 2 L22 8 L22 16 L16 22 L8 22 L2 16 L2 8 Z M8 8 L16 16 M16 8 L8 16",
  info:ring+" M9 11 L12 11 L12 17 M9 17 L15 17 M12 6 L12 8",
  more:ring+" M6 12 L8 12 M11 12 L13 12 M16 12 L18 12",
  search:"M18 10 C18 14.4 14.4 18 10 18 C5.6 18 2 14.4 2 10 C2 5.6 5.6 2 10 2 C14.4 2 18 5.6 18 10 Z M16 16 L22 22",
  down:"M4 8 L12 16 L20 8",up:"M4 16 L12 8 L20 16",
  pulse:"M1 13 L5 13 L8 4 L11 20 L14 10 L17 13 L23 13",
  shell:"M5 6 L11 12 L5 18 M12 17 L19 17",
  app:"M4 6 L20 6 L20 18 L4 18 Z M4 10 L20 10",
  dock:"M4 6 L4 14 M9 6 L9 14 M15 6 L15 14 M20 6 L20 14 M2 18 L22 18",
  status:"M3 6 L21 6 M3 11 L12 11 M3 16 L16 16",
  settings:ring+" M6 12 L18 12 M12 6 L12 18 M8 8 L16 16 M8 16 L16 8",
  wifi:"M2 9 Q12 0 22 9 M5 13 Q12 6 19 13 M8 17 Q12 13 16 17 M11 20 L13 20",
  check:"M3 12 L9 18 L21 5"
};
const badges:Record<string,[keyof typeof paths,string]>={
  xlauncher:["dock","#6359e0"],statusbar:["status","#0085f1"],settings:["settings","#80848b"],
  xwifi:["wifi","#048eff"],xprocs:["pulse","#0e7768"],xcores:["pulse","#2176c8"]
};
type Point={cpu:number;system:number;memory:number;disk?:number[];network?:number[]};
function App() {
  const tab=signal(0), query=signal(""), filter=signal(0), selected=signal("");
  const order=signal("cpu"), descending=signal(true), modal=signal("");
  const paused=signal(false), period=signal(1), started=signal(false), failed=signal(false);
  const data=signal<Snapshot|null>(null), history=signal<Point[]>([]);
  const refs=signal<{scroll?:any;last:number}>({last:0})();
  function refresh() {
    let next:Snapshot;
    try {
      next=host.nativeProcessSnapshot(tabs[tab()].toLowerCase());
      if(!Array.isArray(next.processes)) throw Error();
    } catch {failed.set(true);refs.last=0;return;}
    failed.set(false);
    const now=Date.now(), dt=refs.last?Math.max(0,Math.min(period()*1.5,(now-refs.last)/1000)):0;
    refs.last=paused()?0:now;
    // Only integrate observed intervals. PID reuse cannot inherit a past process's work.
    const previous=new Map((data()?.processes||[]).map(p=>[id(p),p]));
    for(const p of next.processes) {
      const prev=previous.get(id(p));
      p.elapsed=prev?prev.elapsed+dt:0;
      p.sampled=prev?prev.sampled+p.cpu*dt/100:0;
      p.average=p.elapsed?p.sampled*100/p.elapsed:p.cpu;
    }
    const old=data();
    function rates(a:keyof Counters,b:keyof Counters) {
      if(!old||!dt||old[a]==null||next[a]==null||old[b]==null||next[b]==null)return;
      return [Math.max(0,next[a]-old[a])/dt,Math.max(0,next[b]-old[b])/dt];
    }
    data.set(next);
    history.update(old=>[...old.slice(-59),{cpu:next.cpu,system:next.system,
      memory:100*next.memUsed/next.memTotal,disk:rates("readBytes","writeBytes"),network:rates("rxBytes","txBytes")}]);
  }
  if(!started()){started.set(true);refresh();}
  setInterval(()=>{if(!paused()&&Date.now()-refs.last>=period()*1000-50)refresh();},1000);

  const theme=host.p16Theme?.();
  const ink=theme?.ink??"#242428", dim=theme?.muted??"#6f7077", blue=theme?.accent??"#0076ed";
  const bg=theme?.bg??"#f5f5f6", surface=theme?.surface??"#ffffff", edge=theme?.border??"#dadadd";
  const activeInk=theme?.on_accent??"#ffffff", focus=theme?.focus??blue;
  const red=theme?.cursor??"#f43840", cyan=theme?.focus??"#00a8db";
  const size=windowSize(), scale=modern?1:Math.min(Math.max(1,Number(host.nativeDisplayScale)||1),
    Math.max(1,Math.min(size.width/570,size.height/380)));
  const W=Math.floor(size.width/scale), H=Math.floor(size.height/scale);
  const px=(v:number)=>Math.round(v*scale);
  const at=(x:number,y:number,w:number,h:number)=>({position:"absolute",left:px(x),top:px(y),
    width:px(Math.max(1,w)),height:px(Math.max(1,h))});
  const font=(host.p12Font||100)/100;
  function text(value:any,x:number,cy:number,w:number,f=12,c=ink,b=false,align="left") {
    if(modern)f=Math.max(f,13);
    return <Text class={b?"font-bold":""} style={{...at(x,0,w,Math.ceil(f*font)+7),
      top:Math.round(cy*scale-px(f)*font/2)-2,fontSize:px(f),color:c,textAlign:align,numberOfLines:1}}>
      {String(value??"—")}</Text>;
  }
  function icon(key:keyof typeof paths,x:number,y:number,n:number,c=dim) {
    return <Canvas style={at(x,y,n,n)} draw={(ctx:any)=>{
      ctx.scale(px(n)*(host.p12Scale||100)/2400,px(n)*(host.p12Scale||100)/2400);ctx.strokeStyle=c;
      ctx.lineWidth=n<14?3:2;ctx.stroke(new Path2D(paths[key]));
    }}/>;
  }
  const s=data(), procs=s?.processes||[], current=procs.find(p=>id(p)===selected());
  const active=tab(), narrow=W<810, compact=W<630, short=H<470;
  const twoLines=W<Math.ceil(825*font);
  const head=modern?(twoLines?108:60):narrow?96:54, heading=modern?44:26;
  const top=head+heading, foot=short?94:118, rh=modern?(host.p12Touch?44:36):24;
  const hitClass="transition-colors duration-100 hover:border-ew-muted active:border-ew-accent focus:border-ew-focus";
  const hitStyle={borderWidth:1,borderRadius:theme?.radius??6};
  const enabled=!modal();
  const tx=narrow?12:Math.min(376,Math.floor(W*.36)+16);
  const tw=narrow?W-24:Math.min(480,Math.floor(W*.4));
  const tools=narrow?(compact?12:172):tx-154, sx=narrow?tools+150:tx+tw+12, sw=W-sx-15;
  function reset() {selected.set("");refs.scroll?.scrollTo({y:0});}
  function switchTab(i:number) {
    if(tab()===i)return;
    tab.set(i);reset();order.set(["cpu","memory","share","read","received"][i]);
    descending.set(true);
    refresh();
  }
  function commandBar() {
    const start=twoLines?10:160;
    const width=twoLines?W-20:Math.min(Math.floor(W*.5),Math.round(462*font));
    const search=twoLines?Math.max(160,W-260):start+width+12;
    const sw=W-search-10;
    const status=failed()?"Update failed":paused()?"Paused":filters[filter()];
    return <View style={{...at(0,0,W,head),backgroundColor:bg}}>
      {["menu","info","quit"].map((key,i)=>{
        const ok=enabled && (!i || !!current && (i===1||current.canQuit));
        const label=tr(["More","Info","Quit…"][i]);
        return <Button accessibilityLabel={label} disabled={!ok} class={ok?hitClass:""}
          __styleDefaults={{borderColor:edge}} onPress={ok?()=>modal.set(key):undefined}
          style={{...at(10+48*i,8,44,44),...hitStyle,backgroundColor:ok?surface:bg}}>
          {icon(i===0?"more":i===1?"info":"stop",11,11,20,ok?(i===2||(!i&&paused())?red:ink):dim)}
        </Button>;
      })}
      {twoLines && search>=320 && text(tr(status),162,30,search-166,14,paused()||failed()?red:dim)}
      {tabs.map((name,i)=>{
        const w=width/5,on=i===active;
        return <Button accessibilityLabel={tr(name)} class={hitClass} __styleDefaults={{borderColor:on?blue:edge}}
          style={{...at(start+i*w,twoLines?58:8,w-3,44),...hitStyle,backgroundColor:on?blue:surface}}
          onPress={enabled?()=>switchTab(i):undefined}>
          {text(tr(name),0,21,w-5,14,on?activeInk:ink,on,"center")}
        </Button>;
      })}
      <View style={{...at(search,8,sw,44),backgroundColor:surface,...hitStyle,borderColor:edge}}>
        {icon("search",11,12,18)}
        <Input value={query()} disabled={!enabled} placeholder={tr("Search")} onChange={(v:string)=>{if(enabled){query.set(v);reset();}}}
          onKeyPress={e=>{if(e.key==="Escape"){query.set("");reset();}}}
          style={{...at(35,0,sw-(query()?81:40),42),fontSize:15,color:ink,placeholderColor:dim,
            focusColor:focus,cursorColor:focus,selectionColor:theme?.selection,selectionInk:theme?.selection_ink}}/>
        {!!query() && <Button style={at(sw-45,0,44,44)} onPress={enabled?()=>{query.set("");reset();}:undefined}>
          {text("×",0,21,44,18,dim,false,"center")}
        </Button>}
      </View>
    </View>;
  }
  function toolbar() {
    if(modern)return commandBar();
    const status=failed()?"Update failed":paused()?"Paused":filters[filter()];
    const pill="rounded-full border border-[#d7d7d9] bg-[#efeff0]";
    const hit="rounded-full hover:bg-[#e2e2e4] active:bg-[#d4d4d7]";
    return <View style={at(0,0,W,head)}>
      {!compact && text("Activity Monitor",20,19,tools-23,tools<204?12:14,ink,true)}
      {!compact && text(status,20,36,tools-23,11,paused()?red:dim)}
      <View class={pill} style={at(tools,9,74,36)}>
        {["quit","info"].map((key,i)=>{
          const enabled=!!current && (i||current.canQuit);
          return <Button class={enabled?hit:""} style={at(2+i*35,1,34,34)}
            onPress={()=>{if(enabled)modal.set(key);}}>
            {icon(i?"info":"stop",8,8,18,enabled?ink:"#a8a8ad")}
          </Button>;
        })}
      </View>
      <Button class={pill+" hover:bg-[#e2e2e4] active:bg-[#d4d4d7]"} style={at(tools+82,9,56,36)}
        onPress={()=>modal.set("menu")}>
        {icon("more",10,9,18,paused()?red:ink)}
        {icon("down",33,12,12)}
      </Button>
      <View class="rounded-full border border-[#d4d4d6] bg-[#ededee]" style={at(tx,narrow?54:9,tw,36)}>
        {tabs.map((name,i)=>{
          const w=(tw-8)/5, on=i===active;
          return <Button class={on?"rounded-full bg-white border border-[#dadadc]":hit}
            style={at(4+i*w,3,w,30)} onPress={()=>switchTab(i)}>
            {text(name,0,15,w,w<73?11:13,on?ink:"#525257",on,"center")}
          </Button>;
        })}
      </View>
      <View class={pill} style={at(sx,9,sw,36)}>
        {icon("search",11,10,16)}
        <Input value={query()} placeholder="Search" onChange={(v:string)=>{query.set(v);reset();}}
          style={{...at(34,1,sw-62,34),fontSize:px(14),color:ink,placeholderColor:dim}}/>
        {!!query() && <Button style={at(sw-29,2,28,32)} onPress={()=>{query.set("");reset();}}>
          {text("×",0,16,28,18,dim,false,"center")}
        </Button>}
      </View>
    </View>;
  }
  const mounts=s?.mounts||[], net=s?.interfaces?.[0];
  const diskReady=s?.readBytes!=null, netReady=s?.rxBytes!=null;
  const name=(p:Proc)=>p.pid===s?.self?tr("Activity Monitor"):p.name||p.cmd||String(p.pid);
  type Col={key:string;title:string;w:number;get:(p:Proc)=>number|string;format?:(n:any)=>string};
  const cols:Col[]=[];
  const add=(key:string,title:string,w:number,get:Col["get"],format?:Col["format"])=>cols.push({key,title,w,get,format});
  add("name","Process Name",0,name);
  if(active===1) {
    add("memory","Memory",100,p=>p.memory,bytes);
    add("shm","Shared",91,p=>p.shm,bytes);
  }
  if(active===2) {
    const busy=procs.reduce((sum,p)=>sum+p.cpu,0);
    add("share","CPU Share",104,p=>busy?p.cpu*100/busy:0,percent);
    add("average","Avg. CPU %",108,p=>p.average,v=>v.toFixed(2));
  }
  if(active===3) {
    if(diskReady) {
      add("read","Read",102,p=>p.readBytes??0,bytes);
      add("write","Written",102,p=>p.writeBytes??0,bytes);
    } else {
      add("read","Mounts",88,p=>mounts.filter(m=>m.pid===p.pid).length);
      add("driver","Driver",130,p=>mounts.find(m=>m.pid===p.pid)?.driver||"—");
    }
  }
  if(active===4 && netReady) {
    add("received","Received",106,p=>p.rxBytes??0,bytes);
    add("sent","Sent",102,p=>p.txBytes??0,bytes);
  }
  add("cpu","% CPU",82,p=>p.cpu,v=>v.toFixed(1));
  if(!active||active===2)add("sampled","CPU Time*",109,p=>p.sampled,duration);
  add("threads","Threads",90,p=>p.threads);
  if(active!==1)add("memory","Memory",96,p=>p.memory,bytes);
  add("core","Core",65,p=>p.core);
  add("priority","Priority",90,p=>p.priority);
  add("state","State",94,p=>p.state);
  add("pid","PID",64,p=>p.pid);
  add("user","User",87,p=>p.user);
  if(modern)for(const col of cols)col.w=Math.max(col.w,Math.ceil(col.w*font*1.09));
  const sort=cols.find(c=>c.key===order())||cols.find(c=>c.key==="cpu")!;
  let room=W-cols.reduce((sum,c)=>sum+c.w,0);
  for(const key of ["priority","core","state","threads","user","memory","sampled","shm","cpu"]) {
    if(room>=197)break;
    const idx=cols.findIndex(c=>c.key===key && c!==sort && c!==cols[1]);
    if(idx>=0)room+=cols.splice(idx,1)[0].w;
  }
  // Keep name and PID reachable even on a narrow tile at 130% text.
  if(modern)for(let i=cols.length-1;room<150&&i>1;i--)
    if(cols[i]!==sort&&cols[i].key!=="pid")room+=cols.splice(i,1)[0].w;
  cols[0].w=room;
  const q=query().toLowerCase().trim();
  const rows=procs.filter(p=>(!filter()||(filter()===1?p.uid===s?.uid:filter()===2?p.uid<=0:p.cpu>0))
    &&(!q||[name(p),p.cmd,p.user,p.pid,p.state].some(v=>String(v).toLowerCase().includes(q))));
  rows.sort((a,b)=>{
    const x=sort.get(a),y=sort.get(b);
    return (x<y?-1:x>y?1:0)*(descending()?-1:1)||a.pid-b.pid;
  });
  function tableHead() {
    let x=0;
    return <View style={{...at(0,head,W,heading),backgroundColor:surface}}>
      {cols.map((c,i)=>{
        const left=x,on=c===sort;
        x+=c.w;
        return <Button accessibilityLabel={tr(c.title)} class={modern?hitClass:"hover:bg-[#f3f3f5] active:bg-[#e4e4e8]"}
          __styleDefaults={{borderColor:surface}} style={{...at(left,0,c.w,heading),borderWidth:modern?1:0}}
          onPress={!enabled?undefined:()=>{
            descending.set(on?!descending():!["name","pid","user","state"].includes(c.key));
            order.set(c.key);refs.scroll?.scrollTo({y:0});
          }}>
          {i>0 && <View style={{...at(0,heading/2-8,1,16),backgroundColor:edge}}/>}
          {text(tr(c.title),i?4:20,heading/2,c.w-(i?4:20)-(on?21:11),11,modern&&!on?dim:ink,on,i?"right":"left")}
          {on && icon(descending()?"down":"up",c.w-17,heading/2-6,12)}
        </Button>;
      })}
      <View style={{...at(0,heading-1,W,1),backgroundColor:edge}}/>
    </View>;
  }
  function row(item:()=>Proc,index:()=>number) {
    const p=item(), on=id(p)===selected(), self=p.pid===s?.self;
    const terminal=/^(shell|sh|term|xterm|console)$/.test(p.name);
    const badge=Object.hasOwnProperty.call(badges,p.name)?badges[p.name]:null;
    let x=0;
    return <Button key={id(p)} accessibilityLabel={name(p)+" #"+p.pid} onPress={enabled?()=>selected.set(on?"":id(p)):undefined}
      class={modern?hitClass:on?"bg-[#0979ee]":index()%2?"bg-[#f5f5f6] hover:bg-[#e8edf3]":"bg-white hover:bg-[#edf3fa]"}
      __styleDefaults={{borderColor:on?blue:index()%2?bg:surface}}
      style={modern?{width:W,height:rh,borderWidth:1,backgroundColor:on?blue:index()%2?bg:surface}:{width:px(W),height:px(rh)}}>
      {modern&&icon(self?"pulse":terminal?"shell":badge?.[0]||"app",14,rh/2-10,18,on?activeInk:dim)}
      {!modern&&(self||terminal||badge||p.cmd?.startsWith("/apps/")) && <View
        style={{...at(19,4,16,16),borderRadius:px(4),backgroundColor:self||terminal?"#192126":badge?.[1]||"#258af3"}}>
        {icon(self?"pulse":terminal?"shell":badge?.[0]||"app",1,1,14,self?"#43e890":"#ffffff")}
      </View>}
      {cols.map((c,i)=>{
        const left=x+(i?4:43), v=c.get(p);
        x+=c.w;
        return text(c.format?c.format(v):v,left,rh/2,x-left-11,modern?14:11,on?activeInk:ink,false,i?"right":"left");
      })}
    </Button>;
  }

  function footer() {
    if(!s)return null;
    const h=foot-(short?10:26), w=modern?W-20:Math.min(624,W-22), side=Math.floor(w*(modern&&W<690?.37:.34)), chart=w-2*side;
    type Pair=[string,any,string?];
    const points=history();
    let left:Pair[]=[["System",percent(s.system),red],["User",percent(s.user),cyan],["Idle",percent(100-s.cpu)]];
    let right:Pair[]=[["Threads",procs.reduce((a,p)=>a+p.threads,0)],["Processes",procs.length]];
    let title="CPU LOAD", note="* Sampled CPU time";
    let series=points.map(v=>[v.system,v.cpu]), limit=100;
    if(active===1) {
      title="MEMORY USED";note="";
      left=[["Physical RAM",bytes(s.memTotal)],["Used",bytes(s.memUsed)],["Free",bytes(s.memTotal-s.memUsed)]];
      right=[["Kernel",bytes(s.kernelMemory)],["Shared",bytes(s.sharedMemory)],["Processes",procs.length]];
      series=points.map(v=>[0,v.memory]);
    } else if(active===2) {
      title="AVG. CPU LOAD";
      // Average the last ten readings to reveal sustained work without inventing power readings.
      series=points.map((_,i)=>{
        const slice=points.slice(Math.max(0,i-9),i+1);
        return [0,slice.reduce((sum,p)=>sum+p.cpu,0)/slice.length];
      });
      left=[["Battery",s.battery?s.battery.percent+"%":"Unavailable"],["Charging",s.battery?s.battery.charging?"Yes":"No":"—"]];
      right=[["CPU Load",percent(s.cpu)],["Moving Avg",percent(series[series.length-1][1]),cyan],["Active",procs.filter(p=>p.cpu>0).length]];
    } else if(active>=3) {
      const disk=active===3, field=disk?"disk":"network", ready=disk?diskReady:netReady;
      const rates=points[points.length-1]?.[field], a=disk?"Read":"Received", b=disk?"Written":"Sent";
      note="";
      if(ready) {
        left=[[a+"/sec",rates?bytes(rates[0]):"—",cyan],[b+"/sec",rates?bytes(rates[1]):"—",red]];
        right=[[a,bytes(disk?s.readBytes!:s.rxBytes!)],[b,bytes(disk?s.writeBytes!:s.txBytes!)]];
        if(disk)left.push(["Mounts",mounts.length]);
        else if(net?.ip)left.push(["IP",net.ip]);
        title=disk?"DISK I/O":"NETWORK I/O";
        series=[];
        for(let i=points.length-1;i>=0;i--) {
          const pair=points[i][field];
          if(!pair)break;
          series.unshift([pair[1],pair[0]+pair[1]]);
        }
        limit=Math.max(1,...series.map(v=>v[1]));
      } else if(disk) {
        left=[["Mounts",mounts.length],["Drivers",new Set(mounts.map(m=>m.pid)).size]];
        right=[["Root",mounts.find(m=>m.path==="/")?.driver||"—"],["Process I/O","Unavailable"]];
      } else {
        left=[["IP",net?.ip||"—"],["Gateway",net?.gateway||"—"]];
        right=[["Interfaces",s.interfaces?.length??"—"],["Traffic","Unavailable"]];
      }
    }
    function stats(list:Pair[],x:number) {
      return <View style={at(x,3,side-16,h-6)}>
        {list.map(([label,value,color],i)=>{
          const f=modern?13:compact?10:11, cw=side-16;
          const split=Math.min(cw*.55,Math.max(44,(label.length+1)*f*font*.72+4));
          return <View style={at(0,i*21,cw,21)}>
            {i>0 && <View style={{...at(0,0,cw,1),backgroundColor:edge}}/>}
            {text(tr(label)+":",2,11,split,f)}
            {text(typeof value==="string"?tr(value):value,split,11,cw-split-2,f,color||ink,false,"right")}
          </View>;
        })}
      </View>;
    }
    return <View style={at(0,H-foot,W,foot)}>
      <View style={{...at(0,0,W,1),backgroundColor:edge}}/>
      <View style={{...at((W-w)/2,(foot-h)/2,w,h),borderRadius:px(theme?.radius??5),borderWidth:1,borderColor:edge,backgroundColor:surface}}>
        {stats(left,8)}{stats(right,w-side+8)}
        {(modern||note!=="") && text(modern?(failed()?tr("Update failed"):paused()?tr("Paused"):tr(filters[filter()]))+" · "+rows.length:note,8,h-10,side-13,10,dim)}
        <View style={{backgroundColor:edge,...at(side,0,1,h)}}/>
        <View style={{backgroundColor:edge,...at(w-side,0,1,h)}}/>
        {text(tr(title),side,12,chart,10,dim,true,"center")}
        <View style={{backgroundColor:edge,...at(side+10,23,chart-20,1)}}/>
        <Canvas style={at(side+4,26,chart-8,h-29)} drawRects={(rect:any,width:number,height:number)=>{
          const step=1,thick=Math.max(1,px(1),Math.round((host.p12Scale||100)/100));
          const y=(n:number)=>Math.round((height-thick)*(1-Math.min(1,Math.max(0,n/limit))));
          for(let j=1;j>=0;j--) {
            if(!j&&(active===1||active===2))break;
            let prev=-1;
            for(let x=0;x<width && series.length;x+=step) {
              const t=Math.max(0,x*(series.length-1)/Math.max(1,width-1)),i=Math.floor(t);
              const v=series[i][j], next=series[i+1]?.[j]??v;
              const py=y(v+(next-v)*(t-i));
              if(prev<0)prev=py;
              if(py<height-thick)rect(x,py,step,height-py,0,theme?(j?theme.border:theme.bg):j?active===1?0xffc6efd4:0xffc5f1fe:0xffffc5c7);
              rect(x,Math.min(prev,py),step,Math.abs(prev-py)+thick,0,theme?(j?cyan:red):j?active===1?0xff21b957:0xff00b8ec:0xfffa424b);
              prev=py;
            }
          }
        }}/>
      </View>
    </View>;
  }
  function overlay() {
    const mode=modal();
    if(!mode)return null;
    const close=()=>modal.set("");
    const menu=mode==="menu", info=mode==="info" && !!current, quit=mode==="quit"&&current?.canQuit;
    const step=modern?44:30, gap=modern?24:20;
    const w=modern?(menu?Math.min(500,W-22):Math.min(464,W-16)):menu?210:Math.min(380,W-16);
    const h=modern?(menu?5*step+16:info?370:178):menu?314:info?322:162;
    const x=menu&&modern?10:menu?Math.min(W-w-6,tools+18):(W-w)/2, y=menu?Math.max(3,Math.min(H-h-4,modern?56:52)):(H-h)/2;
    function action(label:string,x:number,run:()=>void,danger=false) {
      if(modern)return <Button accessibilityLabel={tr(label)} class={hitClass}
        __styleDefaults={{borderColor:edge}} style={{...at(x,h-56,122,44),...hitStyle,backgroundColor:danger?"#ad3042":bg}} onPress={run}>
        {text(tr(label),0,21,120,14,danger?"#ffffff":ink,true,"center")}
      </Button>;
      return <Button class={danger?"bg-[#e7333d] active:bg-[#ba2228]":"bg-[#ededf0] hover:bg-[#e2e2e6] active:bg-[#d4d4d9]"}
        style={{...at(x,h-44,90,29),borderRadius:px(7)}} onPress={run}>
        {text(label,0,14.5,90,13,danger?"#ffffff":ink,true,"center")}
      </Button>;
    }
    function option(label:string,i:number,fn:()=>void,checked=false) {
      if(modern) {
        const cell=(w-16)/2;
        return <Button class={hitClass} accessibilityLabel={tr(label)} __styleDefaults={{borderColor:surface}}
          style={{...at(7+i%2*cell,7+Math.floor(i/2)*step,cell,step),...hitStyle,backgroundColor:checked?bg:surface}}
          onPress={()=>{fn();close();}}>
          {checked&&icon("check",6,13,16,focus)}
          {text(tr(label),27,21,cell-32,14,ink,checked)}
        </Button>;
      }
      return <Button class="rounded-lg hover:bg-[#e8edf5] active:bg-[#dce8fa]" style={at(7,7+30*i,w-14,30)}
        onPress={()=>{fn();close();}}>
        {checked&&icon("check",5,7,16,blue)}
        {text(label,27,15,w-50,13,checked?blue:ink,checked)}
      </Button>;
    }
    function terminate() {
      if(!quit||!current)return;
      let ok=false;
      try {ok=host.nativeActivityQuit(current.pid,String(current.uuid));} catch {}
      if(ok){selected.set("");close();refresh();}
      else modal.set("error");
    }
    const details=current?[
      ["PID / Parent",current.pid+" / "+current.ppid],["User",current.user],["State",current.state],
      ["CPU",percent(current.cpu)],["CPU Time (sampled)",duration(current.sampled)],
      ["Threads / Core",current.threads+" / "+current.core],["Memory",bytes(current.memory)],
      ["Shared Memory",bytes(current.shm)],["Architecture",s?.arch],["Age",duration(s!.uptime-current.start)]
    ]:[];
    return <View style={at(0,0,W,H)}>
      <Button style={{...at(0,0,W,H),backgroundColor:menu?"#090c1612":"#090c1633"}} onPress={close}/>
      <View style={{...at(x,y,w,h),borderRadius:px(theme?.radius??13),borderColor:edge,borderWidth:1,backgroundColor:surface}}>
        {menu?<View style={at(0,0,w,h)}>
          {option(paused()?"Resume":"Pause",0,()=>{paused.set(!paused());refs.last=0;if(!paused())refresh();})}
          {option("Refresh Now",1,refresh)}
          {filters.map((label,i)=>option(label,i+2,()=>{filter.set(i);reset();},i===filter()))}
          {[1,2,5].map((sec,i)=>option(host.p11Chinese?"每 "+sec+" 秒刷新":"Update every "+sec+" s",i+6,()=>period.set(sec),period()===sec))}
          {option("Cancel",9,close)}
          {!modern&&[2,6,9].map(i=><View class="bg-[#dedee2]" style={at(12,i*30+6,w-24,1)}/>)}
        </View>:info&&current?<View style={at(0,0,w,h)}>
          {text(name(current),18,23,w-36,16,ink,true)}
          {text(current.cmd,18,44,w-36,12,dim)}
          {details.map(([label,value],i)=><View style={{...at(12,60+i*gap,w-24,gap),backgroundColor:i%2?bg:surface}}>
            {text(tr(String(label)),6,gap/2,w/2-18)}
            {text(value,w/2-12,gap/2,w/2-18,12,ink,false,"right")}
          </View>)}
          {current.canQuit&&action("Quit…",16,()=>modal.set("quit"))}
          {action("Done",w-(modern?138:106),close)}
        </View>:<View style={at(0,0,w,h)}>
          {text(tr(quit?"Force Quit Process?":mode==="error"?"Unable to quit process":"Process ended"),18,26,w-36,16,ink,true)}
          {text(current?name(current)+"  (PID "+current.pid+")":tr("The process is no longer available."),18,57,w-36,13)}
          {quit&&text(tr("Unsaved changes may be lost."),18,82,w-36,13,dim)}
          {quit&&action("Cancel",w-(modern?268:204),close)}
          {action(quit?"Force Quit":"Done",w-(modern?138:106),quit?terminate:close,!!quit)}
        </View>}
      </View>
    </View>;
  }
  return <View style={{flex:1,backgroundColor:modern?bg:surface}}
    captureKeys={modal()||query()||selected()?["escape"]:[]} onKeyDown={e=>{
    if(e.key==="escape"){if(modal())modal.set("");else if(query()){query.set("");reset();}else selected.set("");}
  }}>
    {toolbar()}
    {tableHead()}
    <ScrollView ref={(v:any)=>{refs.scroll=v;}} touchScroll={true} style={at(0,top,W,H-foot-top)}>
      <List each={rows} viewport="parent" estimatedItemSize={px(rh)} contentStyle={{width:px(W)}}
        itemStyle={{height:px(rh)}}>{row}</List>
    </ScrollView>
    {!rows.length && text(tr(!s?"Process information unavailable":"No matching processes"),0,(H-foot+top)/2,W,14,dim,false,"center")}
    {footer()}
    {overlay()}
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
