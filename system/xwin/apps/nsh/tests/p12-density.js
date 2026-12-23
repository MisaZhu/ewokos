// Exercise the real TSX runtime. The stub returns the physical bounds
// computed from the length arguments that were sent to native layout.
const assert=require("node:assert/strict");
const {execFileSync}=require("node:child_process");
if(!process.argv[2]) {
  for(const scale of [100,150,200]) for(const font of [90,100,130])
    execFileSync(process.execPath,[__filename,scale,font],{stdio:"inherit"});
  return;
}
const scale=+process.argv[2],font=+process.argv[3],ratio=scale/100;
Object.assign(globalThis,{p12Active:true,p12Scale:scale,p12Font:font});
require("../res/compiler.js");
require("../res/api.js");
require("../res/runtime.js");
let row,paint,measure;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeCompute(){},
  nativeAdd(...args){row=args;return 0;},
  nativeMeasure(size,text){measure=size;return size;},
  nativeBox(){return [0,0,row[10],row[11]];},
  nativeClip(){},nativeRect(){},nativeText(x,y,size){paint=size;}
});
loadApp(`
  import {Text,mount,windowSize} from "nsh";
  const style={width:240,height:44,fontSize:16,paddingHorizontal:12};
  function App() {
    globalThis.logical=windowSize();
    return <Text style={style} onLayout={e=>globalThis.layout=e.bounds}
      onPress={e=>globalThis.point=e}>Hello</Text>;
  }
  mount(App);
`, "Density.tsx");
for(let i=0;i<2;i++) {
  render(240*ratio,120*ratio);
  assert.deepEqual(logical,{width:240,height:120});
  assert.deepEqual(layout.size,{width:240,height:44});
  assert.equal(row[6],12*ratio);
  assert.equal(row[10],240*ratio);
  assert.equal(row[11],44*ratio);
  assert.equal(measure,Math.round(16*ratio*font/100));
  assert.equal(paint,measure);
}
press(220*ratio,20*ratio);
assert.deepEqual(point,{x:220,y:20,width:240,height:44});
