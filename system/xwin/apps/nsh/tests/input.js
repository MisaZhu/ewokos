// A shortcut can focus an input before xim_none releases the modifier.
const assert=require("node:assert/strict");
require("../res/compiler.js");
require("../res/runtime.js");
let next,labels;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeAdd:()=>next++,
  nativeMeasure:(size,line)=>line.length*6,nativeCompute(){},
  nativeBox:id=>[0,0,100,id?35:80],nativeRect(){},
  nativeText:(x,y,size,color,text)=>labels.push(text)
});
loadApp(`
  import {View, mount} from "nsh";
  const Input="Input";
  globalThis.blurs=0;
  function App() {
    return <View><Input masked defaultValue="ab" maxLength={3}
      ref={r=>globalThis.ref=r} onChange={v=>globalThis.changed=v}
      onBlur={()=>globalThis.blurs++} /></View>;
  }
  mount(App);
`, "Input.tsx");
function frame(expected){
  next=0; labels=[];
  render(100,80);
  assert.deepEqual(labels,[expected]);
}
function type(v){keyEvent(v,1,0,0);keyEvent(v,0,0,0);}
frame("••");
globalThis.dispatchKey=()=>globalThis.ref.focus();
keyEvent(17,1,0,17);
type(107);
keyEvent(17,0,0,0);
type(107);
frame("•••");
assert.equal(globalThis.changed,"abk");
type(120);
assert.equal(globalThis.changed,"abk");
type(8);
frame("••");
assert.equal(globalThis.changed,"ab");
press(20,70);
assert.equal(globalThis.blurs,1);
press(10,20);
type(27);
assert.equal(globalThis.blurs,2);
