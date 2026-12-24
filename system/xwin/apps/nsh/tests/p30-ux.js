// Exercise the real NSH clock, focus and animation paths with a deterministic
// native style adapter. Pixel checks on the real backend are in p30_ux.py.
const assert=require("node:assert/strict");
let frame,now=1000;
Date.now=()=>now;
Object.assign(globalThis,{
  nativeWayland:true,p12Scale:100,p12Font:100,p12Touch:true,p12Active:true,
  nativeLog(){},nativeMeasure:(size,s)=>Math.ceil([...s].length*size*.59),
  nativeSignal:()=>1,nativeTouch(){},
  nativeLayout(w,h,rows){return rows.map((_,i)=>[0,i*50,w,44]);},
  nativeXwinEnd(){},nativeXwinNode(){},nativeXwinBegin(){},nativeXwinBatch(){return true;},
  nativeXwinEvent(){return -1;},inspectGalleryFrame(list){frame=list;},
  nativeXwinStyle(tokens,state){return {duration:100,backgroundColor:state&4?0xff0099ff:0xff222222};}
});
delete globalThis.setTimeout;
delete globalThis.setInterval;
for(const file of ["compiler","api","desktop","runtime"])require("../res/"+file+".js");
loadApp(`
  import { View, mount, reduceMotion } from "nsh";
  import { Window } from "nsh/desktop";
  globalThis.pref=reduceMotion;
  globalThis.actions=[];
  mount(()=><Window renderer="nsh-xwin">
    <View class="active:bg-blue" disabled onPress={()=>actions.push(0)} />
    <View class="active:bg-blue" onPress={()=>actions.push(1)} />
    <View class="active:bg-blue" onPress={()=>actions.push(2)} />
  </Window>);
`,"motion.tsx");
function draw(){render(400,400);}
function key(k,shift=false){keyEvent(k,true,shift);keyEvent(k,false,shift);draw();}
p16ThemeChanged({id:1,reduced:false});
draw();
assert(!pref());
key(9);
assert(frame[1].element.state&4);
assert(frame.transitioning);
now+=110;
runTimers();
draw();
assert(!frame.transitioning);
key(13);
assert.deepEqual(actions,[1]);
keyEvent(32,true);
key(9);
keyEvent(32,false);
assert.deepEqual(actions,[1],"changing focus must cancel the armed action");
assert(frame[2].element.state&4);
p16ThemeChanged({id:1,reduced:true});
draw();
assert(pref());
key(9,true);
assert(frame[1].element.state&4);
assert(!frame.transitioning);
assert.equal(frame[1].s.duration,0);
key(32);
assert.deepEqual(actions,[1,1]);
console.log("PASS P30 focus order, disabled target, activation cancellation, transition and live reduced motion");
