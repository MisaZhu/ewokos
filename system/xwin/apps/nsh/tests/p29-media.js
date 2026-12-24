// Real NSH TSX and video controller. QEMU covers native layout and decode.
const assert=require("node:assert/strict"),fs=require("node:fs");
const app=process.argv[2];
if(!app){
  for(const key of ["images","media"])
    require("node:child_process").execFileSync(process.execPath,[__filename,key],{stdio:"inherit"});
  console.log("PASS P29 NSH zoom limits, image navigation, corrupt input, muted playback, seek and narrow controls");
  return;
}
let nodes,now=1000;
Date.now=()=>now;
const calls=[],home="/home/misa";
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:200,p12Font:130,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>[...s].length*size,
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return -1;},inspectGalleryFrame(items){nodes=items;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  nativeDaily(op,arg,value){
    calls.push([op,arg,value]);
    if(op==="home")return home;
    if(op==="list")return arg===home?[{dir:true,name:"box"},{name:"a.png"},{name:"b.jpg"},{name:"broken.png"},{name:"note.txt"}]:[];
    if(op==="photo")return arg.endsWith("broken.png")?null:"80 x 80";
    if(op==="recent")return [home+"/b.jpg",home+"/note.txt"];
    return true;
  },
  p11Service(op,file){
    calls.push([op,file]);
    if(op===8)return file.endsWith("flower.mp4");
    if(op===1)return {ready:false};
  },
  nativeFeature(name){assert.equal(name,"media");require("../res/media.js");}
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule(app+".tsx"),app+".tsx");
const button=label=>nodes.find(n=>n.props.accessibilityLabel===label);
const text=value=>nodes.some(n=>n.label===value);
const frame=(ms=0,w=720,h=540)=>{now+=ms;runTimers();render(w*2,h*2);};
function tap(label,event){
  const b=button(label);
  assert(b?.props.onPress,label);
  b.props.onPress(event);
  frame();
}
frame(); frame();
if(app==="images"){
  assert(!button(home+"/note.txt"));
  tap(home+"/box");
  tap("Parent folder");
  tap(home+"/a.png");
  for(let i=0;i<12;i++)tap("Zoom in");
  assert(button("Zoom in").props.disabled);
  assert(text("80 x 80   400%"));
  tap("Fit");
  for(let i=0;i<3;i++)tap("Zoom out");
  assert(button("Zoom out").props.disabled);
  tap("Next");
  assert(text("b.jpg")&&text("80 x 80   100%"));
  tap("Next");
  assert(text("b.jpg")&&text("Cannot decode image   broken.png"));
  frame(0,360,220);
  tap("Browse");
  assert.deepEqual(calls.at(-1).slice(0,2),["zoom","0"]);
  tap("Recent");
  assert(button(home+"/b.jpg")&&!button(home+"/note.txt"));
  tap(home+"/b.jpg");
  assert(button("Next").props.disabled);
}else{
  const video=()=>nodes.find(n=>n.type==="Video")?.props;
  function open(value){
    nodes.find(n=>n.props.testID==="media-path").props.onChange(value);
    frame();
    tap("Open");
    frame();
  }
  assert.equal(video().volume,0);
  tap("Play");
  frame(500);
  assert.equal(video().frame,500);
  assert.equal(video().volume,0);
  tap("Pause");
  frame(700);
  assert.equal(video().frame,500);
  tap("Seek",{nativeValue:.6});
  assert.equal(video().frame,3000);
  tap("Restart");
  assert.equal(video().frame,0);
  open("");
  assert(!calls.some(([op])=>op===1));
  assert(button("Play").props.disabled);
  open("https://invalid.test/a.mp4");
  assert(!calls.some(([op])=>op===8));
  open(home+"/bad.wav");
  assert(button("Play").props.disabled);
  open(home+"/bad.mp4");
  assert(!video());
  tap("Sample");
  frame(0,480,360);
  assert.equal(video().volume,0);
  assert(button("Play")&&button("Unmute")&&button("Seek"));
}
