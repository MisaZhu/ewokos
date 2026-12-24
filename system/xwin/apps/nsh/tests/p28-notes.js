// The native service is exercised by QEMU and p28-notes-storage.c.
// Here a conflicting writer returns -2 after the UI begins editing.
const assert=require("node:assert/strict"),fs=require("node:fs");
let nodes,dirty=false,closing=false,clock=Date.now(),writes=[];
Date.now=()=>clock;
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>[...s].length*20,
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){},inspectGalleryFrame(rows){nodes=rows;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(op,id,text){
    if(op==="library")return [{id:5,rev:3,text:"当前正文"},{id:1,rev:1,text:"older"}];
    if(op==="dirty")dirty=id==="1";
    if(op==="close"){const value=closing;closing=false;return value;}
    if(op==="store"){writes.push([id,text]);return id==="new"?6:-2;}
    return null;
  }
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule("notes.tsx"),"notes.tsx");
let w=1276;
const draw=()=>render(w*2,1080);
const field=()=>nodes.find(n=>n.props.testID?.startsWith("notes-text"));
const tap=label=>{
  const n=nodes.find(n=>n.props.accessibilityLabel===label&&n.props.onPress);
  assert(n,"missing "+label);n.props.onPress();draw();
};
const fire=delay=>{clock+=delay;runTimers();draw();};
draw();
assert.equal(field().value,"当前正文");
field().props.onChange("改动");draw();
assert(dirty);
fire(400);
assert.equal(writes.length,0);
fire(300);
assert.deepEqual(writes,[["5","改动"]]);
assert(nodes.some(n=>n.label==="Changed on disk"));
tap("New");
assert.equal(field().value,"改动");
closing=true;
fire(150);
assert(dirty);
tap("Save copy");
assert(!dirty);
assert.deepEqual(writes.at(-1),["new","改动"]);
assert.equal(field().value,"改动");
tap("older");
assert.equal(field().value,"older");
tap("Actions");
tap("Larger");
tap("Close");
assert.equal(field().s.fontSize,19*2);
w=320;draw();
tap("Library");
tap("改动");
assert.equal(field().value,"改动");
console.log("PASS Notes debounce, external conflict, guarded close, Save copy, size and compact library");
