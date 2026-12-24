// Partial replay must not discard another component’s Window.state edge.
const assert=require("node:assert/strict");
for(const f of ["compiler","api","base","desktop","runtime"])require("../res/"+f+".js");
let width=300,rows;
const requests=[], calls=[];
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeMeasure:(_,s)=>s.length*5,nativeLog(){},
  nativeFrame:(index,flags)=>requests.push([index,flags]),
  nativeDesktop(cmd,id,tracked){
    calls.push([cmd,id]);
    if(cmd==="state"){assert.equal(tracked,1);return [0,0,width,200,0,1,0];}
    return cmd==="display"?[0,0,900,600]:true;
  },
  nativeLayout(w,h,items){return items.map(()=>[0,0,w,h]);},
  nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  inspectGalleryFrame(nodes){rows=nodes;}, reads:0
});
loadApp(`
import {Window} from "nsh/desktop";
import {Text,View,mount,signal} from "nsh";
const count=signal(0),show=signal(true);
const win=Window.open(()=><Text>popup</Text>);
function Reader(){
  globalThis.reads++;
  return <Text>{show()?win.state()?.bounds.size.width:"off"}</Text>;
}
function Other(){return <Text>{count()}</Text>;}
globalThis.stateTest={count,show,win,reopen:()=>Window.open(()=><Text>other</Text>)};
mount(()=><Window renderer="nsh-xwin"><View><Reader/><Other/></View></Window>);
`,"App.tsx");
function frame(){render(400,300);requests.length=0;}
frame();
stateTest.count.set(1);frame();
assert.equal(reads,1);
width=350;desktopEvent(1,4);
assert.deepEqual(requests,[[0,1]]);
frame();
assert(rows.some(n=>n.label==="350"));
stateTest.show.set(false);frame();
desktopEvent(1,4);
assert.deepEqual(requests,[]);
console.log("Retained Window.state subscriptions OK");

desktopEvent(1,1);
const other=stateTest.reopen();
assert.equal(other.index,stateTest.win.index);
calls.length=0;
const old=stateTest.win;
assert.equal(old.state(),null);
old.focus();old.close();old.minimize();old.restore();old.requestAttention();
old.setMode("maximized");old.set({title:"expired"});old.setBounds({size:{width:123}});
assert.deepEqual(calls,[]);
other.focus();other.set({title:"new"});
assert.deepEqual(calls,[["focus",1],["title",1]]);
console.log("Expired window handles ignored after slot reuse");
