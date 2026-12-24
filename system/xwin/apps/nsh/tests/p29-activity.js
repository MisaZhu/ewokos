// Use NSH TSX, virtual list, timers and semantic state. Only the OS boundary
// is mocked. No signal is ever sent to the host or guest.
const assert=require("node:assert/strict"),fs=require("node:fs");
let nodes,hit,uuid="123456789",failure=false,now=2000;
Date.now=()=>now;
const requests=[],kills=[];
const make=(name,pid,cpu,memory,canQuit)=>({name,pid,ppid:2,state:"Running",user:"misa",
  uid:1,cmd:"/apps/"+name,uuid:pid===41?uuid:String(pid),cpu,memory,canQuit,
  threads:2,core:0,start:1,shm:128,priority:1});
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil([...s].length*size*.59),
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return hit;},inspectGalleryFrame(list){nodes=list;},nativeIcon(){},
  nativeXwinStyle(){return {};},
  nativeActivityQuit(...args){kills.push(args);return false;},
  nativeProcessSnapshot(tab){
    requests.push(tab);
    if(failure)throw Error("no data");
    return {uid:1,self:40,cpu:5,system:3,user:2,uptime:12,cores:[5],arch:"aarch64",
      memUsed:1024,memTotal:4096,kernelMemory:128,sharedMemory:12,
      processes:[make("activity",40,1,128,false),make("editor",41,2,64,true)]};
  }
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(fs.readFileSync(__dirname+"/../../activity/res/App.tsx","utf8"),"App.tsx");
const theme={id:4,dark:1,bg:0xff171e1a,surface:0xff202a24,ink:0xffe4ede6,muted:0xffa2b3a7,
  accent:0xff9ccfa6,on_accent:0xff111713,focus:0xffa7d9ae,selection:0xff9ccfa6,
  cursor:0xffeac58a,border:0xff34463b,gap:8,radius:8,font:0};
const draw=(width=960,height=540)=>render(width*2,height*2);
const button=label=>nodes.find(n=>n.props.accessibilityLabel===label);
const rows=()=>nodes.map(n=>n.props.accessibilityLabel).filter(x=>x?.includes(" #"));
const tick=()=>{now+=1100;runTimers();draw();};
function tap(label){
  const n=button(label);
  assert(n?.props.onPress,label);
  hit=n.id;press(4,4);draw();
}
p16ThemeChanged(theme);draw();
assert.deepEqual(rows(),["editor #41","Activity Monitor #40"]);
tap("Memory");
assert.deepEqual(rows(),["Activity Monitor #40","editor #41"]);
for(const label of ["Energy","Disk","Network"])tap(label);
assert.deepEqual(requests,["cpu","memory","energy","disk","network"]);
tap("More");tap("Pause");
tick();
assert.equal(requests.length,5);
tap("More");tap("Resume");
assert.equal(requests.length,6);
tap("Activity Monitor #40");
assert(!button("Quit…").props.onPress);
tap("editor #41");tap("Info");
assert.equal(keyEvent(27,true),false);
keyEvent(27,false);draw();
assert(!button("Done"));
tap("Quit…");tap("Cancel");
assert.equal(kills.length,0);
tap("Quit…");
uuid="123456790";
tick();
assert(!button("Force Quit"));
assert(nodes.some(n=>n.label==="Process ended"));
tap("Done");
tap("editor #41");tap("Quit…");tap("Force Quit");
assert.deepEqual(kills,[[41,uuid]]);
assert(nodes.some(n=>n.label==="Unable to quit process"));
tap("Done");
failure=true;tick();
assert(nodes.some(n=>n.label?.startsWith("Update failed")));
failure=false;tick();
globalThis.p11Chinese=true;
p16ThemeChanged({...theme,surface:0xff123456});
draw(560,440);
assert(button("内存").s.height>=88);
assert(nodes.some(n=>n.s.backgroundColor===0xff123456));
assert(rows().includes("活动监视器 #40"));
console.log("PASS Activity Monitor samples, pause, PID reuse, cancel, failed quit, recovery, compact Chinese theme");
