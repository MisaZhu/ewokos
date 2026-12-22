// Exercise real TSX and hook lifetimes; only the native platform is stubbed.
const assert=require("node:assert/strict");
delete globalThis.setInterval;
for(const f of ["compiler","api","base","desktop","runtime"])require("../res/"+f+".js");
let list,target=-1,changes,now=100,signals=0,touches=0;
Date.now=()=>now;
Object.assign(globalThis,{
 nativeLog(){},nativeMeasure:(_,s)=>s.length*5,nativeSignal:()=>signals++,nativeTouch(){touches++},
 nativeLayout(w,h,rows){return rows.map(()=>[0,0,160,40]);},
 nativeXwinBegin(){},nativeXwinBatch(w,h,rows){changes=rows;return true;},
 nativeXwinEvent(){return target;},nativeXwinValue(){return .8;},
 nativeDesktop(action){return action==="display"?[0,0,900,600]:true;},
 inspectGalleryFrame(rows){list=rows;},runs:{root:0,static:0,reader:0,stable:0,derived:0,clean:0,interval:0}
});
loadApp(`
import {Window} from "nsh/desktop";
import {View,Text,mount,signal,batch,effect,cleanup,untracked,computed} from "nsh";
import {Switch,Slider} from "nsh/base";
const r=globalThis.runs;
const left=signal(0),right=signal(2),pick=signal(true),aux=signal(0);
const visible=signal(true),prefix=signal("A"),expand=signal(false);
let exported;
const ignored=signal(0);
globalThis.watch=[];
const stable=()=>{r.stable++;return right()*2;};
const downstream=()=>exported()*3;
function Reader(){
  r.reader++;
  return <Text>{"read"+(pick()?left():right())}</Text>;
}
function Static(){
  r.static++;
  untracked(left);untracked(ignored);
  return <Text>static</Text>;
}
function Stateful(){
  const x=signal(0);
  x.set(7);
  globalThis.bump=()=>x.update(i=>i+1);
  return <Text>{"own"+x()}</Text>;
}
function Inputs(p){
  const local=p.prefix.toLowerCase();
  const cached=computed(()=>{r.derived++;return local+right()},[local]);
  const other=computed(()=>local+aux());
  const same=computed(stable);
  exported=computed(()=>local==="a"?1:2);
  return <Text>{cached()+" "+other()+" "+same()+" "+aux()}</Text>;
}
function External(){
  const triple=computed(downstream);
  effect(()=>globalThis.watch.push(triple()));
  return <Text>{"x"+triple()}</Text>;
}
function Wrapper(){return <Inputs prefix={prefix()}/>;}
function Growing(){return <View><Text>start</Text>{expand()&&<Text>extra</Text>}</View>;}
function Child(){
  cleanup(()=>r.clean++);
  setInterval(()=>r.interval++,10);
  return <Text>{"child"+left()}</Text>;
}
function Parent(){return <View>{visible()&&<Child/>}</View>;}
function Controls(){
  return <View><Switch checked={false} onChange={()=>{}}/><Slider value={0} onChange={()=>{}}/></View>;
}
function App(){
  r.root++;
  return <View><Growing/><Static/><Reader/><Stateful/><Wrapper/><External/><Parent/><Controls/></View>;
}
function Popup(){return <View><Reader/><Static/></View>;}
globalThis.test={ignored,left,right,pick,aux,visible,prefix,expand,batch,
 open:()=>Window.open(Popup,{renderer:"nsh-xwin"})};
mount(()=><Window renderer="nsh-xwin">{App}</Window>);
`,"App.tsx");
const frame=()=>{
 render(300,300);
 for(const n of list){assert.equal(list[n.id],n);assert.equal(n.parent,n.args[0]);}
};
const label=t=>list.find(n=>n.label===t);
const {left,right,pick,aux,visible,prefix,expand,batch}=test;
frame();
assert(label("own7")&&label("read0")&&label("a2 a0 4 0")&&label("x3"));
const original=label("static");
test.ignored.set(1);frame();
assert.equal(runs.root,1);
assert.deepEqual(watch,[3]);
bump();frame();
assert(label("own8"));
batch(()=>{left.set(3);left.set(4);expand.set(true);aux.set(1);});
frame();
assert(label("extra")&&label("read4")&&label("child4")&&label("a2 a1 4 1"));
assert.equal(label("static"),original);
assert.equal(runs.stable,1);
assert.equal(runs.derived,1);
assert.equal(runs.reader,2);
prefix.set("B");frame();
assert(label("b2 b1 4 1")&&label("x6"));
assert.deepEqual(watch,[3,6]);
assert.equal(runs.derived,2);
assert.equal(runs.stable,1);
pick.set(false);frame();
const reader=runs.reader;
left.set(9);frame();
assert.equal(runs.reader,reader);
assert(label("child9"));
right.set(8);frame();
assert(label("read8")&&label("b8 b1 16 1"));
assert.equal(runs.derived,3);
assert.equal(runs.stable,2);
now+=11;runTimers();
assert.equal(runs.interval,1);
batch(()=>{visible.set(false);left.set(10);expand.set(false);});
frame();
assert.equal(runs.clean,1);
assert(!label("child10")&&!label("extra"));
now+=11;runTimers();
assert.equal(runs.interval,1);
assert.equal(runs.root,1);
assert.equal(runs.static,1);
target=list.find(n=>n.props.__control==="SwitchButton").id;
press(2,2);frame();
assert.equal(changes[target][14].checked,false);
target=list.find(n=>n.props.__control==="Slider").id;
const before=touches;
dragAt(2,2,0);dragAt(22,2,1);dragAt(32,2,2);frame();
assert(touches>before);
assert.equal(changes[target][14].value,0);
assert.equal(runs.root,1);
test.open();
desktopEvent(1,0);frame();
desktopEvent(0,0);
right.set(12);frame();
assert(label("read12")&&label("b12 b1 24 1"));
assert.equal(runs.root,1);
desktopEvent(1,0);frame();
assert(label("read12"));
assert.equal(runs.static,2);
desktopEvent(1,1);
right.set(13);frame();
assert(label("read13"));
assert.equal(runs.reader,reader+5);
console.log("Reactive regions, derived caches, controlled edits, cleanup and surfaces OK");
