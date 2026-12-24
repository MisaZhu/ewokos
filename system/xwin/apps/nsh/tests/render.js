// Supply measured boxes to exercise post-layout wrapping and clipped hits.
// The real Taffy layout calculations are covered by rust/ffi.rs.
const assert = require("node:assert/strict");
require("../res/compiler.js");
require("../res/runtime.js");
let next, reset=0, labels;
const boxes=[[0,0,100,45],[0,0,100,45],[0,0,100,140],[0,0,50,42],[0,70,50,32]];
Object.assign(globalThis,{
  nativeSignal:()=>1, nativeTouch(){},
  nativeCompute(w,h){if(!w&&!h){next=0;reset++;}},
  nativeBox:id=>boxes[id], nativeMeasure:(size,line)=>5*line.length,
  nativeAdd:()=>next++, nativeClip(){}, nativeRect(){},
  nativeText:(x,y,size,color,text)=>labels.push(text)
});
globalThis.presses=0;
globalThis.frames=0;
loadApp(`
  import {View, Text, mount} from "nsh";
  function App() {
    globalThis.frames++;
    return <View><Scroll><View>
      <Text>first line second</Text>
      <View onPress={()=>globalThis.presses++} />
    </View></Scroll></View>;
  }
  const Scroll="Scroll";
  mount(App);
`, "Reflow.tsx");
function frame(){
  next=0; labels=[];
  render(100,45);
  assert.equal(next,5);
}
frame();
assert.equal(reset,1);
assert.equal(globalThis.frames,1);
assert.deepEqual(labels,["first line","second"]);
press(10,75);
assert.equal(globalThis.presses,0);
assert.equal(scrollAt(10,10,68),1);
frame();
assert.deepEqual(labels,[]);
press(10,8);
assert.equal(globalThis.presses,1);
assert.equal(scrollAt(10,10,-68),1);
frame();
assert.deepEqual(labels,["first line","second"]);

// Gallery Text, Scroll and Canvas compose sentences with conditional
// components, numeric labels and badges nested under inline views.
boxes[0]=[0,0,600,45];
loadApp(`
  import {View, Text, mount, Each, signal} from "nsh";
  function Badge({children}) {
    const count=signal(3);
    return <View><Text>{children} {count()}</Text></View>;
  }
  const Image="Image";
  function Sentence() {
    return <Text>
      {"Status "}<If when={true}><View><Text>LIVE</Text></View></If>
      {" "}<Badge>♥</Badge>{" "}
      <Each of={[1,2]}>{v=><Text>{v()}</Text>}</Each>
      <If when={false} else={<Text>%</Text>}>{missing()}</If>
      <Image alt=" logo"/><View/>
    </Text>;
  }
  mount(Sentence);
`, "Inline.tsx");
for(let i=0;i<2;i++){
  next=0; labels=[];
  render(600,45);
  assert.deepEqual(labels,["Status LIVE ♥ 3 12% logo"]);
}
