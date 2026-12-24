const assert=require("node:assert/strict");
for(const f of ["compiler","api","base","runtime"])require(__dirname+"/../res/"+f+".js");
let next=0,list,target=-1;
Object.assign(globalThis,{
 nativeLog(){},nativeMeasure:(_,s)=>s.length*5,nativeSignal:()=>next++,nativeTouch(){},
 nativeLayout(w,h,rows){return rows.map(()=>[0,0,160,40])},
 nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinEvent(){return target;},nativeXwinValue(){},
 inspectGalleryFrame(rows){list=rows;}
});
loadApp(`
import {Window} from "nsh/desktop";
import {View,Text,mount,signal} from "nsh";
let shared;
function Tick() {
  const count=signal(0);
  shared=count;
  return <View onPress={()=>count.set(count()+1)}><Text>Tick</Text></View>;
}
function Sibling(){return <Text>{shared()}</Text>;}
function Toggle(){
  const on=signal(false);
  return [<View onPress={()=>on.set(!on())}><Text>Toggle</Text></View>,on()?<Text>extra</Text>:null];
}
mount(()=><Window renderer="nsh-xwin"><View><Tick/><Sibling/><Toggle/></View></Window>);
`,"App.tsx");
const frame=()=>render(200,200);
frame();
let count=0,expanded=false;
for(const label of ["Tick","Toggle","Tick","Toggle"]){
 const n=list.find(n=>n.label===label);target=n.parent;
 const old=list;
 press(2,2);frame();
 // Shared signal has one consumer. Toggle changes the number of direct
 // children, which needs the structural fallback.
 assert.equal(!!list.regionOwner,label==="Tick");
 if(label==="Tick"){
   assert.equal(old[1],list[1]);
   assert.equal(old[4],list[4]);
   assert.notEqual(old[3],list[3]);
 }
 if(label==="Tick")count++;else expanded=!expanded;
 assert.equal(list[3].label,String(count));
 assert.equal(list.some(n=>n.label==="extra"),expanded);
 const snapshot=()=>list.map(n=>[n.id,n.parent,n.type,n.label,n.args]);
 const after=snapshot();
 frame();
 assert.deepEqual(snapshot(),after);
}
