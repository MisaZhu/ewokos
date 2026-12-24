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
const requests=[];
globalThis.nativeDaily=(...args)=>{
  requests.push(args);
  return args[0]==="dpi"?3111:true;
};
loadApp(`
  import { mount,signal } from "nsh";
  import { Window } from "nsh/desktop";
  import { Appearance,Display } from "./appearance";
  const display=signal(false);
  mount(()=><Window id="main" renderer="nsh-xwin">{display()?
    <Display prefs={{width:2560,height:1440}} onClose={()=>display.set(false)}/>:
    <Appearance onClose={()=>display.set(true)}/>}</Window>);
`,"Settings.tsx");
const t={id:4,dark:1,bg:0xff171e1a,surface:0xff202a24,ink:0xffe4ede6,muted:0xffa2b3a7,
   accent:0xff9ccfa6,on_accent:0xff111713,focus:0xffa7d9ae,selection:0xff9ccfa6,
   cursor:0xffeac58a,border:0xff34463b,gap:8,radius:8,font:0};
let width=2552; const draw=()=>render(width,1080);
const button=label=>nodes.find(n=>n.props.accessibilityLabel===label);
function tap(label){
  const n=button(label);
  assert(n?.props.onPress,label);
  hit=n.id;press(4,4);draw();
}
p16ThemeChanged(t);
draw();
const sent=(...args)=>assert.deepEqual(requests.at(-1),args);
assert(!button("Apply").props.onPress);
tap("Tokyo Night");sent("theme","preview","5");
p16ThemeChanged({...t,id:5,preview:1});draw();
assert(!button("Solid").props.onPress);
tap("Cancel");sent("theme","cancel","0");
tap("Import TOML");sent("theme","preview","9");
p16ThemeChanged({...t,id:9,preview:1});draw();
tap("Apply");sent("theme","apply","9");
p16ThemeChanged(t);draw();
tap("Solid");sent("customize","1","2");
tap("Accent");sent("customize","2","1");
tap("Medium");sent("customize","3","1");
tap("Reset styles");sent("customize","4","0");
tap("Back");
assert(nodes.some(n=>n.label==="2560 × 1440"));
tap("150%");tap("120%");tap("Save");sent("dpi-save","2311");
tap("Defaults");tap("Save");sent("dpi-save","3111");
width=708;globalThis.p11Chinese=true;draw();
tap("返回");tap("晨曦");sent("customize","1","1");
tap("深色");sent("theme","preview","2");
tap("返回");tap("200%");tap("保存");sent("dpi-save","3111");
console.log("PASS P25 appearance, preview guard, import, style fields, resolution and scaling in English and Chinese");
