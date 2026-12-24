// Render the production browser using a deterministic file service. QEMU
// covers real disks, clickable bounds, context menus, and thumbnail pixels.
const assert=require("node:assert/strict"),fs=require("node:fs");
const home="/home/misa", root=home+"/test", sub=root+"/target";
const dirs={
  [home]:[{name:"test",dir:true}],
  [root]:[{name:"target",dir:true},{name:"A"},{name:"中"},{name:"C"}],
  [sub]:[]
};
let nodes,requested,events=[],tick=Date.now(),fail=false;
Date.now=()=>tick;
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>[...s].length*20,
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){},inspectGalleryFrame(rows){nodes=rows;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(action,path){
    if(action==="home")return home;
    if(action==="list")return dirs[path];
    if(action==="requested")return requested;
    if(action==="recent")return [root+"/中"];
    return null;
  },
  nativeFiles(op,path,dest){
    events.push([op,path,dest]);
    if(op==="stat")return {ok:true,size:512,mtime:123,mode:420,uid:100};
    if(op==="step")return {ok:!fail,done:true,progress:100,error:"collision"};
    if(op==="copy")dirs[sub].push({name:path.split("/").pop()});
    return {ok:true,done:false,progress:0};
  }
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule("files.tsx"),"files.tsx");
let w=1276;
const draw=()=>render(w*2,1080);
const button=label=>nodes.find(n=>n.props.accessibilityLabel===label&&n.props.onPress);
const tap=label=>{const b=button(label);assert(b,"missing "+label);b.props.onPress();draw();};
const text=label=>nodes.some(n=>n.label===label);
const field=()=>nodes.find(n=>n.type==="Input"&&n.props.testID==="files-search");
const fire=()=>{tick+=50;runTimers();draw();};
draw();
tap("Expand test");
assert(button("target"));
tap(root);tap(root);
assert(button(root+"/中"));
tap("Grid");tap("List");
field().props.onChange("中");draw();
assert(button(root+"/中")&&!button(root+"/A"));
tap("Clear");
tap("Multi-select");tap(root+"/A");tap(root+"/中");tap("Selection");tap("Copy");
tap(sub);tap(sub);
tap("Paste");
fire();
assert(button(sub+"/中")&&button(sub+"/A"));
assert.deepEqual(events.filter(e=>e[0]==="copy"),[
  ["copy",root+"/A",sub+"/A"],["copy",root+"/中",sub+"/中"]]);
button(sub+"/中").props.onLongPress();draw();
assert(!button(sub+"/中").props.onContextMenu);
tap("Properties");
assert(text("512 B"));tap("Close");
tap("Selection");tap("Delete");
tap("Cancel");fire();
assert(!events.some(e=>e[0]==="delete"));
tap("Selection");tap("Delete");tap("Delete");
fail=true;fire();
assert(text("中 · collision"));
tap("Close");
tap("Recent");assert(button(root+"/中"));
tap("Home");
w=380;draw();tap("Places");tap("Root");
assert(text("Cannot read directory"));
console.log("PASS Files tree, compact navigation, grid, search, queue, modal isolation, cancellation and errors");
