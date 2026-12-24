import { Button, Canvas, Input, List, ScrollView, Text, View, mount, signal, windowSize } from "nsh";
import { Window } from "nsh/desktop";

type Proc = {
  pid: number; ppid: number; uid: number; uuid: number | string;
  name: string; cmd: string; user: string; state: string;
  cpu: number; memory: number; threads: number; core: number;
};
type Snapshot = { cpu: number; memUsed: number; memTotal: number; cores: number[]; processes: Proc[] };
type Column = "name" | "pid" | "cpu" | "memory" | "core" | "threads" | "user";
const host = globalThis as any;
const ink="#153831", dim="#627a76", green="#087e66", mint="#ddf5ec", purple="#6351d0";
const white="#ffffff", line="#dfeae6";
const pct=(n:number)=>Number.isFinite(n)?Math.max(0,Math.min(100,n)):0;
const percent=(n:number)=>n.toFixed(1)+"%";
const id=(p:Proc)=>p.pid+"/"+p.uuid;
function bytes(n:number) {
  if(!Number.isFinite(n) || n<0) return "—";
  let i=0;
  while(n>=1024 && i<4) {n/=1024; i++;}
  return n.toFixed(i===0||n>=100?0:i===3?2:1)+" "+["B","KB","MB","GB","TB"][i];
}
const titles={name:"Process",pid:"PID",cpu:"CPU",memory:"Memory",core:"Core",threads:"Threads",user:"User"};
const countLabel=(n:number,unit:string,plural=unit+"s")=>n+" "+(n===1?unit:plural);
const palette=[["#e0f4ed","#077b63"],["#e9e6ff","#6953c9"],["#e0efff","#2c70bc"],
  ["#ffe9d9","#ae5519"],["#fce4ee","#aa4273"],["#dff2f6","#177488"]];
function read() {
  try {
    const s:Snapshot=host.nativeProcessSnapshot();
    if(s && Array.isArray(s.cores) && Array.isArray(s.processes)) return s;
  } catch {}
  return null;
}
type Sample = { data: Snapshot; time: number };
function wave(values:number[],scale:number,limit:number,cursor:number) {
  return (rect:(x:number,y:number,w:number,h:number,r:number,color:number)=>void,w:number,h:number)=>{
    const thickness=Math.max(2,Math.round(2*scale));
    for(let j=0;j<4;j++) rect(0,Math.round(j*(h-1)/3),w,1,0,0xff286257);
    for(let i=1;i<6;i++) rect(Math.round(i*w/6),0,1,h,0,0xff21574f);
    if(!values.length) return;
    const last=values.length-1;
    const dx=Math.max(1,Math.floor(1.25*scale)), radius=Math.round(4*scale);
    const end=w-radius-1;
    const py=(v:number)=>Math.round(radius+(h-2*radius)*(1-pct(v)/limit));
    let prev=py(values[0]);
    for(let col=0;last>0 && col<=end;col+=dx) {
      const t=last*col/Math.max(1,end);
      const i=Math.floor(t), u=t-i, smooth=u*u*(3-2*u);
      const high=py(values[i]+((values[i+1]??values[i])-values[i])*smooth);
      const mid=Math.round((high+h)/2);
      rect(col,high,dx,mid-high,0,0xff238b71);
      rect(col,mid,dx,h-mid,0,0xff1a6959);
      rect(col,Math.min(prev,high)-1,dx,Math.abs(prev-high)+thickness,0,0xff6ef2be);
      prev=high;
    }
    const k=cursor<0?last:cursor;
    const pos=Math.max(radius,last?Math.round(k*end/last):end);
    if(cursor>=0)rect(pos,0,thickness,h,0,0xffedfff8);
    rect(pos-radius,py(values[k])-radius,radius*2,radius*2,radius,0xff9cffd3);
  };
}
function App() {
  const history=signal<Sample[]>([]), cursor=signal(-1);
  const paused=signal(false), error=signal(false), started=signal(false);
  const query=signal(""), core=signal(-1), page=signal(0), selected=signal("");
  function refresh() {
    const next=read();
    error.set(!next);
    if(next) {
      history.update(v=>{
        // Retain complete samples only, bounding the records held on large systems.
        let count=next.processes.length, first=v.length;
        while(first>0 && v.length-first<59 && (count+=v[first-1].data.processes.length)<=4096) first--;
        return [...v.slice(first),{data:next,time:Date.now()}];
      });
      if(core()>=next.cores.length) core.set(-1);
    }
  }
  if(!started()) {started.set(true);refresh();}
  // NSH registers each interval once by component slot and clears it on unmount.
  setInterval(()=>{if(!paused())refresh();},1000);

  const size=windowSize();
  const s=Math.min(Math.max(1,Number(host.nativeDisplayScale)||1),
    Math.max(1,Math.min(size.width/540,size.height/365)));
  const W=Math.floor(size.width/s),H=Math.floor(size.height/s);
  const small=W<680, tiny=W<500, short=H<475;
  const margin=tiny?9:small?14:22, width=W-2*margin;
  const px=(n:number)=>Math.round(n*s);
  const at=(x:number,y:number,w:number,h:number)=>({
    position:"absolute",left:px(x),top:px(y),width:px(Math.max(1,w)),height:px(Math.max(1,h))});
  const block=(x:number,y:number,w:number,h:number,c:string,r=0)=>({
    ...at(x,y,w,h),backgroundColor:c,borderRadius:px(r)});
  function text(label:any,x:number,y:number,w:number,f=14,c=ink,b=false,center=false,origin=0,field?:Column) {
    // Round origin and local inset separately, including fractional display scales.
    return <Text key={field} style={{position:"absolute",left:origin+px(x),top:px(y),
      width:px(Math.max(1,w)),height:px(f+7),fontSize:px(f),color:c,fontWeight:b?700:400,
      textAlign:center?"center":"left",numberOfLines:1}}>{String(label)}</Text>;
  }
  function icon(path:number[],x:number,y:number,n:number,c:string) {
    return <Canvas style={at(x,y,n,n)} draw={(ctx:any)=>{
      ctx.scale(n*s/20,n*s/20);
      ctx.beginPath();ctx.moveTo(path[0],path[1]);
      for(let i=2;i<path.length;i+=2)ctx.lineTo(path[i],path[i+1]);
      ctx.strokeStyle=c;ctx.lineWidth=2.2;ctx.stroke();
    }}/>;
  }
  const samples=history(), values=samples.map(v=>pct(v.data.cpu));
  const limit=Math.min(100,Math.ceil(Math.max(10,...values)/10)*10);
  const past=cursor()>=0, sample=samples[past?cursor():samples.length-1];
  const stamp=new Date(sample?.time??0);
  const clock=[stamp.getHours(),stamp.getMinutes(),stamp.getSeconds()].map(n=>String(n).padStart(2,"0")).join(":");
  const snap=sample?.data,procs=snap?.processes??[],cores=snap?.cores??[];
  const reset=()=>{page.set(0);selected.set("");};
  const searchWidth=tiny?Math.max(85,W-176):small?182:236;
  const pauseW=tiny?62:94, pauseX=W-margin-pauseW, searchX=pauseX-12-searchWidth;
  const head=short?52:66, cardsH=H<350?0:short?76:tiny?90:118;
  const gap=tiny?7:14, cpuW=Math.floor((width-gap)*(tiny ? .5 : .645));
  const ramW=width-cpuW-gap;
  const mem=snap?.memTotal?pct(snap.memUsed*100/snap.memTotal):0;
  const cardPad=tiny?10:16,large=short||tiny?23:small?28:35;
  const plotX=small?112:148;
  const coreTop=head+cardsH+(cardsH?12:0);
  const coreH=short?34:48, groupW=tiny?45:74;
  const cellW=(width-groupW)/Math.max(1,cores.length);
  const choose=(n:number)=>{core.set(core()===n?-1:n);reset();};
  function review(event?:{x:number;width:number}) {
    if(!samples.length) return;
    const fraction=event?Math.max(0,Math.min(1,event.x/Math.max(1,event.width-px(4)-1))):0;
    const index=Math.round((samples.length-1)*fraction);
    cursor.set(index);
    paused.set(true);
    if(core()>=samples[index].data.cores.length)core.set(-1);
  }
  function ProcessTable() {
    const sort=signal<Column>("cpu"), desc=signal(true);
    const q=query().trim().toLowerCase(), key=sort(), direction=desc()?-1:1;
    const filterCore=core(), selection=selected();
    const rows=!q && filterCore<0?procs.slice():procs.filter(p=>(filterCore<0||p.core===filterCore) &&
      (!q || [p.name,p.pid,p.cmd,p.user].some(v=>String(v).toLowerCase().includes(q))));
    rows.sort((a,b)=>{
      const x=a[key],y=b[key];
      return (x===y?0:x<y?-1:1)*direction || a.pid-b.pid;
    });
    const picked=selection?rows.find(p=>id(p)===selection):undefined;
    const tableY=coreTop+coreH+(short?6:14), footer=short?34:44;
    const header=short?28:34, rh=short?31:38;
    const capacity=Math.max(1,Math.floor((H-tableY-header-footer)/rh));
    const total=Math.max(1,Math.ceil(rows.length/capacity));
    const current=Math.min(total-1,page()),start=current*capacity;
    const shown=rows.slice(start,start+capacity);
    const columns:Column[]=tiny?["name","pid","cpu","memory"]:
        small?["name","pid","cpu","memory","core"]:["name","pid","cpu","memory","core","threads","user"];
    const ends=tiny?[0,.39,.56,.75,1]:small?[0,.35,.5,.67,.87,1]:[0,.305,.428,.56,.704,.81,.905,1];
    const cx=(i:number)=>Math.round(width*ends[i]);
    const fields=columns.slice(1).map((col,k)=>({
      col,origin:px(cx(k+1)),wide:cx(k+2)-cx(k+1)
    }));
    const turn=(d:number)=>{selected.set("");page.set(Math.min(total-1,Math.max(0,current+d)));};
    const detailH=78, tableBottom=H-footer;
    const pickedIndex=shown.findIndex(p=>p===picked);
    const pickedY=tableY+header+pickedIndex*rh;
    // Anchor to the selected row even when the list is shorter than a page.
    // When a live sort moves that row off this page, dock to the lower edge.
    const detailTop=pickedIndex<0 ? tableBottom-detailH :
      pickedY+rh+detailH<=tableBottom ? pickedY+rh : pickedY-detailH;
    return <>
      <View style={block(margin,tableY,width,tableBottom-tableY,white,12)}>
        {columns.map((col,i)=>{
          const w=cx(i+1)-cx(i), active=key===col;
          const label=col==="threads" && w<76?"Thr":col==="memory" && w<67?"Mem":titles[col];
          return <Button key={col} style={at(cx(i),0,w,header)}
          onPress={()=>{desc.set(key===col?!desc():col!=="name"&&col!=="user");sort.set(col);reset();}}>
          {text(label,i?0:13,header/2-8,w-(i?0:13)-(active?14:0),12,active?green:dim,true,i>0)}
          {active && icon(desc()?[3,6,10,13,17,6]:[3,13,10,6,17,13],i?w/2+label.length*3.7-5:71,header/2-6,12,green)}
        </Button>;
        })}
        <ScrollView style={at(0,header,width,tableBottom-tableY-header)}
          onWheel={(delta:number)=>{if(delta)turn(delta>0?1:-1);}}>
          <List each={shown} viewport="parent" estimatedItemSize={px(rh)}
            contentStyle={{width:px(width)}} itemStyle={{height:px(rh)}}>
            {(item:()=>Proc,index:()=>number)=>{
              const p=item(),j=index();
              const rowKey=id(p),active=selection===rowKey;
              const [bg,fg]=palette[Array.from(p.name||"").reduce((a,c)=>a+c.charCodeAt(0),0)%palette.length];
              const name=p.name||p.cmd||String(p.pid);
              return <Button key={rowKey} onPress={()=>selected.set(active?"":rowKey)}
                style={{...block(0,0,width,rh,active?mint:j%2?"#f8fbfa":white),
                  borderTopWidth:1,borderTopColor:"#edf2f0"}}>
                {active && <View style={block(0,1,3,rh-2,green,1)}/>}
                <View style={block(10,(rh-24)/2,24,24,bg,7)}>
                  {text(name.replace(/^\/+/, "").slice(0,1).toUpperCase(),0,5,24,13,fg,true,true)}
                </View>
                {text(name,42,rh/2-8,cx(1)-47,14,ink,true)}
                {fields.map(({col,origin,wide})=>{
                  const val=col==="memory"?bytes(p.memory):col==="cpu"?percent(p.cpu):col==="core"&&p.core<0?"—":p[col];
                  // Each cell is already absolutely positioned. Keep text as
                  // native labels without a second container around every field.
                  const label=text(val,1,rh/2-7,wide-2,13,col==="cpu"?green:col==="memory"?purple:dim,col==="cpu",true,origin,col);
                  if(col!=="cpu" || !((wide-14)*p.cpu>=400))return label;
                  const bar=block(7,rh-5,(wide-14)*pct(p.cpu)/100,3,"#54cba6",1);
                  bar.left+=origin;
                  return [<View key="cpu-bar" style={bar}/>,label];
                })}
              </Button>;
            }}
          </List>
        </ScrollView>
        {!rows.length && text(error()?"Could not read processes":"No matching processes",0,header+20,width,15,dim,false,true)}
      </View>
      {picked && <Button onPress={()=>selected.set("")} style={block(margin,detailTop,width,detailH,"#143e39",12)}>
        {text((picked.name||"Process")+"   ·   PID "+picked.pid,14,8,width-58,15,white,true)}
        {text("×",width-42,11,38,19,"#b9ece1",true,true)}
        {text((picked.state||"Unknown")+"    PPID "+picked.ppid+"    UID "+picked.uid+
          "    "+picked.user+"    "+countLabel(picked.threads,"thread")+"    Heap "+bytes(picked.memory),14,32,width-28,13,"#b5e8d9")}
        {text(picked.cmd||picked.name,14,54,width-28,12,"#e1f4ef")}
      </Button>}
      {text(past&&(short||cpuW<=plotX+155)?"History  "+clock:countLabel(rows.length,"process","processes")+(core()>=0?"   ·   Core "+core():""),margin+3,H-footer/2-10,width-190,13,dim)}
      {text((current+1)+" / "+total,W-margin-188,H-footer/2-10,83,13,ink,true,true)}
      {[-1,1].map((d,i)=>{
        const enabled=current+d>=0 && current+d<total;
        return <Button key={i} onPress={()=>turn(d)} style={block(W-margin-99+i*50,H-footer/2-14,45,28,enabled?white:"#e9f0ed",8)}>
          {icon(i?[7,3,14,10,7,17]:[13,3,6,10,13,17],14,6,16,enabled?green:"#a8bab4")}
        </Button>;
      })}
    </>;
  }
  const dot=past?green:error()?"#d67a31":paused()?"#939f9a":"#12b48a";
  return <View style={{flex:1,backgroundColor:"#f3f8f6"}}>
    <View style={block(searchX,head/2-17,searchWidth,34,white,11)}>
      <Canvas style={at(9,8,17,17)} draw={(ctx:any)=>{
        ctx.scale(17*s/20,17*s/20);
        ctx.strokeStyle=dim; ctx.lineWidth=2;
        ctx.beginPath(); ctx.arc(8.5,8.5,6.5,0,2*Math.PI);
        ctx.moveTo(13,13); ctx.lineTo(18.5,18.5); ctx.stroke();
      }}/>
      <Input key="find" value={query()} placeholder={small?"Search":"Name, PID or user"}
        onChange={(v:string)=>{query.set(v);reset();}}
        style={{...at(31,0,searchWidth-57,34),fontSize:px(13),color:ink,placeholderColor:"#829490"}}/>
      {query() && <Button onPress={()=>{query.set("");reset();}} style={at(searchWidth-27,2,26,30)}>
        {text("×",0,8,26,18,dim,true,true)}</Button>}
    </View>
    {text(tiny?"xprocs":small?"Processes":"Activity Monitor",margin,head/2-13,Math.min(searchX-margin-4,small?128:240),tiny?16:small?18:19,ink,true)}
    {searchX>margin+(small?235:345) && <View style={at(margin+(small?136:246),head/2-8,94,23)}>
      <View style={block(0,6,8,8,dot,4)}/>
      {text(past?"History":error()?"Error":paused()?"Paused":"Live",15,0,76,13,error()?"#b66122":dim)}</View>}
    <Button onPress={()=>{paused.set(!paused()); if(!paused()){cursor.set(-1);refresh();}}}
      style={block(pauseX,head/2-17,pauseW,34,paused()?green:"#dcece6",11)}>
      {!tiny && (paused()?icon([5,3,16,10,5,17,5,3],12,8,17,white):
        <View style={at(15,10,12,14)}><View style={block(0,0,4,14,green,1)}/><View style={block(7,0,4,14,green,1)}/></View>)}
      {text(past?"Live":paused()?"Resume":"Pause",tiny?0:28,8,pauseW-(tiny?0:31),13,paused()?white:green,true,true)}
    </Button>
    {cardsH>0 && <View style={block(margin,head,cpuW,cardsH,"#124c43",16)}>
      {text("CPU usage",cardPad,short?7:13,cpuW-cardPad,13,"#b8e6d9",true)}
      {text(snap?percent(snap.cpu):"—",cardPad,short?30:36,plotX-10,large,white,true)}
      {!short && !tiny && text(countLabel(cores.length,"core"),cardPad,83,112,13,"#b8e6d9")}
      {cpuW>plotX+56 && <Canvas style={at(plotX,15,cpuW-plotX-cardPad,cardsH-(short?26:46))}
        onPress={review} cachePaint={true} drawRects={wave(values,s,limit,cursor())}/>}
      {!short && cpuW>plotX+155 && text(past?"History  "+clock:countLabel(samples.length,"sample"),plotX,cardsH-26,cpuW-plotX-18,11,"#aad9cb")}
      {!short && cpuW>plotX+370 && text(past?"Pick another time":"Click for history",plotX+140,cardsH-26,cpuW-plotX-227,11,"#bcf8e4",false,true)}
      {!short && cpuW>plotX+235 && text("Max "+limit+"%",cpuW-87,cardsH-26,82,11,"#aad9cb",false,true)}
    </View>}
    {cardsH>0 && <View style={block(margin+cpuW+gap,head,ramW,cardsH,"#ebe9fd",16)}>
      {text("Memory",cardPad,short?7:13,ramW-2*cardPad,13,"#57489f",true)}
      {!tiny && text(snap?percent(mem):"—",ramW-81,short?7:12,71,14,purple,true,true)}
      {text(snap?bytes(snap.memUsed):"—",cardPad,short?27:35,ramW-2*cardPad,large-3,"#433688",true)}
      {!short && !tiny && text(snap?"Total "+bytes(snap.memTotal):"",cardPad,72,ramW-2*cardPad,12,"#6b60a6")}
      <View style={block(cardPad,cardsH-17,ramW-2*cardPad,6,"#d6d1f6",3)}>
        {mem>0 && <View style={block(0,0,(ramW-2*cardPad)*mem/100,6,"#7768df",3)}/>}
      </View>
    </View>}
    <Button onPress={()=>choose(-1)} style={block(margin,coreTop,groupW-6,coreH,core()<0?green:white,10)}>
      {text("All",0,coreH/2-9,groupW-6,13,core()<0?white:dim,true,true)}
    </Button>
    {cores.map((v,i)=><Button key={i} onPress={()=>choose(i)}
      style={block(margin+groupW+i*cellW,coreTop,cellW-4,coreH,core()===i?mint:white,9)}>
      {text(cellW<56||(cellW>=78 && cellW<105)?i:"Core "+i,0,short?4:9,cellW<78?cellW-4:cellW*.5,12,core()===i?green:dim,true,true)}
      {cellW>=78 && text(Math.round(pct(v))+"%",cellW*.45,short?4:9,cellW*.5,12,ink,true,true)}
      <View style={block(6,coreH-11,cellW-16,4,"#e4eeeb",2)}/>
      {v>0 && <View style={block(6,coreH-11,(cellW-16)*pct(v)/100,4,green,2)}/>}
      {core()===i && <View style={block(5,0,cellW-14,3,green,1)}/>}
    </Button>)}
    <ProcessTable key="table"/>
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{App}</Window>);
