// Verify the extended native ABI, including Gallery auto-selection. Mocking
// native hits separately from geometry catches accidental JS-only dispatch.
const assert=require("node:assert/strict");
for(const module of ["compiler","api","base","desktop","runtime"])
  require("../res/"+module+".js");
let next=0,target=-1,value,controls=[],events=[],paints=[];
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeDesktop(){},
  nativeAdd:()=>next++,nativeBox:()=>[0,0,200,100],nativeMeasure:(s,t)=>t.length*6,
  nativeCompute(w,h){if(!w&&!h)next=0;},
  nativeClip(){},nativeText(){assert.fail("unexpected direct text drawing");},
  nativeRect(){assert.fail("unexpected direct rect drawing");},
  nativeXwinBegin(){controls=[];},
  nativeXwinNode(id,parent,type,...args) {
    assert.equal(id,controls.length);
    const [flags,text,paint,meta]=args.slice(8);
    controls.push({id,parent,type,flags,text,meta});
    paint?.custom?.();
  },
  nativeXwinEnd(){paints.push("end");},
  nativeXwinEvent(kind,x,y,v) {
    events.push([kind,v]);
    return target;
  },
  nativeXwinValue(id) {assert.equal(id,target);return value;},
  trace:[],record:t=>trace.push(t),
});
loadApp(`
  import {View,Text,mount} from "nsh";
  import {Window} from "nsh/desktop";
  import {Switch,Toggle,Radio,Checkbox,Slider,Tree,TextView,Menu,MenuItem,DataTable} from "nsh/base";
  mount(()=><Window id="main"><View>
    <Switch checked={false} onChange={e=>record(e.checked)}/>
    <Toggle pressed={true} onChange={e=>record(e.pressed)}/>
    <Radio checked={true} onChange={()=>record("unexpected radio")}/>
    <Radio checked={false} onChange={e=>record(e.checked)}/>
    <Checkbox checked={true} onChange={e=>record(e.checked)}/>
    <Slider min={10} max={50} step={2} value={20}
      onChange={e=>record(e.value)} onChangeEnd={()=>record("end")}/>
    <Tree defaultExpanded={["docs"]} items={[{id:"docs",label:"Docs",children:[{id:"a",label:"A"}]}]}
      onExpandedChange={e=>record(e.expanded.length)}/>
    <TextView markdown="two lines"/>
    <Menu open={true}><MenuItem title="Close"/></Menu>
    <DataTable columns={[{key:"x",title:"X"}]} data={[{x:1}]} />
    <View __hover={yes=>record(yes?"in":"out")}/>
    <View dragValue="item"/>
    <View onDrop={e=>record(e.value)}/>
  </View></Window>);
`,"gallery/App.tsx");
render(200,100);
const all=type=>controls.filter(n=>n.type===type);
const first=type=>all(type)[0];
assert.deepEqual(all("SwitchButton").map(n=>n.meta.checked),[false,true,true,false]);
assert.equal(first("Checkbox").meta.checked,true);
assert.equal(first("Slider").meta.value,.25);
assert.equal(first("Slider").flags,9);
assert.equal(first("Grid").meta.columns,1);
assert.equal(first("Text").text,"two lines");
assert.ok(first("Menu") && first("MenuItem"));
assert.deepEqual(all("TreeItem").map(n=>[n.parent,n.text,n.meta.depth,n.meta.branch]),[
  [first("Tree").id,"Docs",0,true],[first("Tree").id,"A",1,false]]);
function click(n,v) {target=n.id;value=v;press(5,5);}
for(const n of all("SwitchButton"))click(n,!n.meta.checked);
click(first("Checkbox"),false);
click(first("TreeItem"),false);
assert.deepEqual(trace,[true,false,true,false,0]);
trace.length=0;
target=first("Slider").id;
dragAt(10,10,0);
value=.5;dragAt(80,10,1);
value=1;dragAt(250,10,2);
assert.deepEqual(trace,[30,50,"end"]);
trace.length=0;
target=controls.find(n=>n.flags&32).id;
hoverAt(10,10);
target=-1;hoverAt(250,10);
target=controls.find(n=>n.flags===8).id;
dragAt(10,10,0);
target=controls.find(n=>n.flags===64).id;
dragAt(90,10,1);dragAt(90,10,2);
assert.deepEqual(trace,["in","out","item"]);
assert.deepEqual(events.slice(-5),[["hover",0],["hover",0],["drag",0],["drag",1],["drag",2]]);
assert.deepEqual(paints,["end"]);
