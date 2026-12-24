// Load the production TSX compiler and NSH tree. Only the platform and
// compositor are substituted. QEMU exercises layout and actual writes.
const assert=require("node:assert/strict"),fs=require("node:fs");
let list,target,preview=false,cancel=true,available=true,readOnly=false,dpi=3111;
const state={width:2560,height:1440,profile:0,clock:0,ime:0,keyboard:0,network:"Offline",
  battery:-1,charging:0,volume:-1,brightness:35,brightnessControl:0,workspace:1,spaces:4,layout:3,
  apps:[{id:14,key:"network",label:"Network",available:true,pinned:false,running:false}],
  keys:[{id:1,key:"terminal",label:"Terminal",binding:"Alt+Enter",defaultBinding:"Alt+Enter"}],
  machine:"QEMU",arch:"aarch64",cores:4,memory:1024**3,uptime:3570};
const events=[];
Object.assign(globalThis,{
  nativeWayland:true,p11Dark:false,p12Scale:200,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil([...s].reduce((w,c)=>w+(c.codePointAt(0)>255?size:size*.59),0)),
  nativeSignal:()=>1,nativeTouch(){},nativeLayout(w,h,rows){return rows.map(()=>[0,0,w,h]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinEvent(){return target;},inspectGalleryFrame(nodes){list=nodes;},
  nativeModule:name=>fs.readFileSync(__dirname+"/../res/p11/"+name,"utf8"),
  testTheme:()=>({preview,id:preview?2:0,wallpaper:0,icons:0,font:0,gap:8,radius:6,
    ink:"#222222",surface:"#ffffff",bg:"#dddddd",accent:"#004400",muted:"#333333",border:"#999999"}),
  nativeDaily(op,k,v){
    if(op==="prefs")return available?structuredClone(state):null;
    if(op==="dpi")return dpi;
    if(op==="dpi-save")return dpi=+k;
    events.push([op,k,v]);
    if(op==="theme"){
      if(k==="cancel"&&!cancel)return false;
      preview=k==="preview";
      p16ThemeChanged(testTheme());
      return true;
    }
    if(readOnly)return false;
    if(op==="pref"){
      if(k==="pin"||k==="unpin")state.apps[0].pinned=k==="pin";
      else if(k in state)state[k]=Number(v);
      return true;
    }
    if(op==="shortcut"){
      if(v==="Alt+E")return false;
      state.keys[0].binding=v;
      return true;
    }
  }
});
delete globalThis.setInterval;
delete globalThis.setTimeout;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
loadApp(nativeModule("settings.tsx"),"settings.tsx");
let width=1276;
const draw=()=>render(width*2,1080);
const button=label=>list.find(n=>n.props.accessibilityLabel===label&&n.props.onPress);
const tap=label=>{const b=button(label);assert(b,"missing "+label);b.props.onPress();draw();};
const text=label=>list.some(n=>n.label===label);
const field=(name)=>list.find(n=>n.type==="Input"&&(!name||n.props.testID===name));
const type=value=>{field().props.onChange(value);draw();};
const shortcut=()=>{keyEvent(44,true,false,true);keyEvent(44,false,false,true);draw();};
draw();
tap("Dark");
assert(preview);
cancel=false;
tap("Desktop");
assert(preview&&text("Could not cancel preview. Try again."));
cancel=true;
tap("Desktop");
assert(!preview&&button("Tablet"));
tap("Tablet");tap("Time");
assert.equal(state.profile,2);
assert.equal(state.clock,1);
tap("Pinned apps");tap("Pin");
assert(state.apps[0].pinned);
tap("Unpin");
assert(!state.apps[0].pinned);
tap("Workspaces");tap("Add space");tap("Tiled");tap("3");
assert.deepEqual([state.spaces,state.layout,state.workspace],[5,1,3]);
tap("Input");tap("Pinyin");
assert.equal(state.ime,1);
tap("Touch and window controls");tap("150%");tap("Save");
assert.equal(dpi,2111);
tap("Shortcuts");tap("Terminal");
const bind=value=>{field("p25-binding").props.onChange(value);draw();tap("Save");};
bind("Alt+E");
assert.equal(state.keys[0].binding,"Alt+Enter");
assert(text("Check the keys, conflicts and write access."));
bind("Alt+U");
assert.equal(state.keys[0].binding,"Alt+U");
tap("Terminal");tap("Default");tap("Save");
assert.equal(state.keys[0].binding,"Alt+Enter");
tap("Power and sound");
assert(text("No device reading")&&text("Read-only device")&&!button("Brightness +")&&!button("Volume +"));
tap("Network");tap("Wi-Fi networks");
assert.deepEqual(events.at(-1),["pref","launch","14"]);
tap("Plugins");tap("Manage plugins");
assert.deepEqual(events.at(-1),["pref","plugins","0"]);
tap("Session");tap("Manage session");
assert.deepEqual(events.at(-1),["pref","session","0"]);
tap("About");assert(text("QEMU")&&text("1024 MiB"));
shortcut();assert(button("Dark"));
tap("Dark");type("拼音");assert(button("Input")&&!button("Desktop"));
field().props.onSubmit();draw();
assert(!preview&&button("English"));
tap("Appearance");tap("Dark");tap("Back");assert(!preview);
tap("Ewok UI");shortcut();assert(button("Dark"));
width=420;draw();
assert(!button("Dark"));
type("missing keyword");assert(text("No matches"));
tap("Clear");type("CLOCK");tap("Desktop");assert(!field());
readOnly=true;tap("Hybrid");assert(text("Change rejected. Check the service and try again."));
assert.equal(state.profile,2);
shortcut();assert(field());
globalThis.p11Chinese=true;draw();
type("volume");tap("电源与声音");assert(text("设备未提供读数"));
console.log("PASS P25 routes, search, cancellation, bridge writes, failure states and shortcuts");
