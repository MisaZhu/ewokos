// Use the actual NSH TSX compiler and renderer. Fake only the device-facing
// layout, style decoder and hit-testing boundary; QEMU checks their pixels.
const assert=require("node:assert/strict"),fs=require("node:fs");
let nodes,hit,styles=[];
Object.assign(globalThis,{
  nativeWayland:true,p11Dark:true,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil([...s].length*size*.59),
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return hit;},inspectGalleryFrame(list){nodes=list;},
  nativeIcon(){},nativeXwinStyle(tokens,state){styles.push([tokens,state]);return {};},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8")
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(`
  import { mount } from "nsh";
  import { Window } from "nsh/desktop";
  import { Showcase } from "./showcase";
  import { Button as legacy } from "./ui";
  import { Button } from "@ewok/ui";
  globalThis.same=legacy===Button;
  mount(()=><Window id="main" renderer="nsh-xwin"><Showcase onClose={()=>globalThis.closed=true}/></Window>);
`,"Settings.tsx");
assert(globalThis.same);
const t={id:4,dark:1,bg:0xff171e1a,surface:0xff202a24,ink:0xffe4ede6,muted:0xffa2b3a7,
   accent:0xff9ccfa6,on_accent:0xff111713,focus:0xffa7d9ae,selection:0xff9ccfa6,
   cursor:0xffeac58a,border:0xff34463b,gap:8,radius:8,font:0};
const draw=()=>render(1440,1080);
const button=label=>nodes.find(n=>n.props.accessibilityLabel===label);
function tap(label){
  const n=button(label);
  assert(n?.props.onPress,label);
  hit=n.id;press(4,4);draw();
}
p16ThemeChanged(t);
draw();
assert(styles.some(([x])=>x.includes("bg-[#202a24]")));
assert(styles.some(([x])=>x.includes("text-[#e4ede6]")));
assert(styles.every(([x])=>!x.includes("-ew-")));
assert(!button("Disabled").props.onPress);
assert(button("Save").s.height>=44);
assert(nodes.items.some(r=>r?.[13]?.icon?.[5]?.includes("<svg")));
keyEvent(9,true);keyEvent(9,false);draw();
assert(styles.some(([x,state])=>x.includes("focus:border-[#a7d9ae]")&&(state&4)));
tap("Notifications");
assert(!button("Show badges").props.onPress);
tap("Notifications");
assert(button("Show badges").props.onPress);
tap("Add");
assert(nodes.some(n=>n.label==="Level · 47%"));
function chord(code) {
  assert.equal(keyEvent(code,true),false);
  assert.equal(keyEvent(code,false),false);
  draw();
}
tap("Restore");
assert(nodes.dialog && button("OK"));
tap("Close"); // A stale native target behind the dialog is rejected.
assert(!globalThis.closed);
chord(27);
assert(!nodes.dialog);
tap("Save");chord(9);chord(13);
assert(!nodes.dialog && !button("Saved in memory"));
tap("Save");tap("Confirm");
assert(button("Saved in memory"));
tap("Add");
assert(nodes.some(n=>n.label==="Level · 52%"));
tap("Restore");
assert(nodes.some(n=>n.label==="Level · 47%"));
tap("Save");chord(13);
assert(button("Saved in memory"));
tap("Lists");tap("Go to");tap("Files");
tap("Search");tap("Home");
assert(button("Home"));
tap("Controls");
p16ThemeChanged({...t,surface:0xff3b4252});
draw();
assert(styles.some(([x])=>x.includes("bg-[#3b4252]")));
tap("Close");
assert(globalThis.closed);
console.log("PASS P21 package identity, live semantic classes, focus, icons, controls, dialog, menu and command palette");
