// Exercise the real TSX against a minimal in-memory version of the daily API.
// Real ext3 readback, keyboard input and visual checks are covered by QEMU.
const assert=require("node:assert/strict"), fs=require("node:fs");
let nodes,active=0,now=100000,dirty=false,tick,attempts=0;
const home="/home/misa",file=home+"/demo.js",disk=new Map([[file,"const demo=1;"]]),opened=[];
Date.now=()=>now;
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:100,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>[...s].length*10,
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return -1;},inspectGalleryFrame(items){nodes=items;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  setInterval:f=>{tick=f;return 1;},
  nativeDaily(op,arg,value){
    if(op==="home")return home;
    if(op==="list")return arg===home?[{name:"demo.js",dir:false}]:null;
    if(op==="tab"){active=+arg;return true;}
    if(op==="dirty"){dirty=arg==="1";return true;}
    if(op==="read"){opened[active]=disk.get(arg);return opened[active];}
    if(op==="blank"){opened[active]=null;return true;}
    if(op==="save"){
      attempts++;
      if(disk.get(arg)!==opened[active])return "File changed on disk";
      disk.set(arg,value);opened[active]=value;return true;
    }
    return null;
  }
});
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule("editor.tsx"),"editor.tsx");
const frame=(w=720,h=540)=>render(w,h);
const field=id=>nodes.find(n=>n.props.testID===id);
const doc=()=>nodes.find(n=>n.props.codeEditor);
function tap(label){
  const n=nodes.find(i=>i.props.accessibilityLabel===label);
  assert(n?.props.onPress,label);
  n.props.onPress();frame();
}
function delay(){now+=2000;tick();frame();}
frame();
tap("Actions");tap("Open path");
field("doc-open").props.onChange(file);frame();tap("OK");
assert.equal(doc().value,disk.get(file));
doc().props.onChange("user change");frame();delay();
assert(dirty);assert.equal(attempts,0);
tap("Actions");tap("Auto-save");
tap("New tab");doc().props.onChange("draft");frame();delay();
assert.equal(active,1);assert.equal(attempts,1);assert(dirty);
assert.equal(disk.get(file),"user change");assert.equal(doc().value,"draft");
delay();assert.equal(attempts,1);
tap("demo.js");doc().props.onChange("unsaved");frame();
disk.set(file,"updated externally");delay();
assert.equal(attempts,2);assert(dirty);assert.equal(disk.get(file),"updated externally");
assert(nodes.find(n=>n.label?.includes("Auto-save stopped")));
tap("Cancel");delay();assert.equal(attempts,2);
assert.equal(doc().value,"unsaved");
tap("Actions");tap("Close tab");
frame(360,220);tap("Cancel");assert.equal(doc().value,"unsaved");
console.log("PASS P28 default off, background tab save, unnamed draft, external conflict, no retry, cancel close");
