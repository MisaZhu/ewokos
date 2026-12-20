// Verify the JS/native widget boundary independently of the C++ renderer.
// Layout is supplied in client coordinates just like tests/render.js.
const assert=require("node:assert/strict");
require("../res/compiler.js");
require("../res/api.js");
require("../res/desktop.js");
require("../res/runtime.js");
let widgets=[],events=[],next=0,edit="",frames=0;
const boxes=[
  [0,0,200,200], [0,0,80,30], [0,0,80,30], [0,30,120,28],
  [0,60,100,60], [0,60,100,120], [0,60,100,120], [0,60,100,120],
  [0,120,80,30], [0,300,80,30],
];
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeDesktop(){},
  nativeAdd:()=>next++,nativeBox:id=>boxes[id],
  nativeMeasure:(size,label)=>label.length*5,
  nativeCompute(w,h){if(!w&&!h)next=0;},
  nativeClip(){},nativeRect(){assert.fail("direct rect painting");},
  nativeText(){assert.fail("direct text painting");},
  nativeXwinBegin(w,h){assert.equal(w,200);assert.equal(h,200);widgets=[];},
  nativeXwinNode(id,parent,kind,...args){
    assert.equal(id,widgets.length);
    assert.ok(parent<id);
    const [flags,text,paint]=args.slice(8);
    widgets.push({kind,flags,text,paint});
    if(kind==="EditLine")edit=text;
  },
  nativeXwinEnd(){frames++;},
  nativeXwinEvent(kind,x,y,value) {
    events.push(kind);
    if(kind==="key"){
      assert.equal(x,3);
      edit=value===8?edit.slice(0,-1):edit+String.fromCharCode(value);
      return 3;
    }
    if(kind==="scroll")return 4;
    if(kind==="press")return x>35?-1:y<30?1:3;
    return -1;
  },
  nativeXwinScroll:id=>{assert.equal(id,4);return 23;},
  nativeXwinEdit:id=>{assert.equal(id,3);return edit;},
  presses:0,wheels:0,query:"",
});
loadApp(`
  import {Button,View,Input,Canvas,ScrollView,List,Text,mount} from "nsh";
  import {Window} from "nsh/desktop";
  mount(()=><Window renderer="nsh-xwin">
    <View>
      <Button onPress={()=>globalThis.presses++}>Apply</Button>
      <Input value={globalThis.query} onChange={v=>globalThis.query=v} />
      <ScrollView onWheel={d=>{globalThis.wheels+=d;return false;}}>
        <List viewport="parent" each={["row"]}>{item=><Text>{item()}</Text>}</List>
      </ScrollView>
      <Canvas drawRects={rect=>rect(1,2,4,8,0,0xff336699)}/>
      <Text>clipped</Text>
    </View>
  </Window>);
`,"WidgetTest.tsx");
function frame(){next=0;render(200,200);}
frame();
assert.deepEqual(widgets.map(n=>n.kind),["View","Button","Label","EditLine","Scroll","List","View","Label","Canvas","Label","View"]);
assert.equal(widgets[2].text,"Apply");
assert.equal(widgets[2].paint.lines[0][4],"Apply");
assert.equal(widgets[1].flags,1);
assert.equal(widgets[3].flags,2);
assert.equal(widgets[4].flags,4);
assert.equal(widgets[4].paint.max,60);
assert.equal(widgets[4].paint.offset,0);
assert.equal(widgets[9].paint,null);
assert.deepEqual(widgets[8].paint.rects,[[1,122,4,8,0,0xff336699]]);
press(12,12);
press(50,12); // Native miss inside the JS bounds must stay a miss.
assert.equal(presses,1);
scrollAt(50,33,30);
scrollAt(50,65,40);
assert.equal(wheels,40);
press(12,40);
frame();
assert.equal(widgets[3].flags,18);
assert.equal(widgets[4].paint.offset,23);
for(const value of [65,0x6838,127]){
  keyEvent(value,true,false,false);
  keyEvent(value,false,false,false);
}
assert.equal(query,"A");
frame();
assert.equal(widgets[3].text,"A");
assert.equal(frames,3);
assert.deepEqual(events,["press","press","scroll","scroll","press","key","key","key"]);
// Empty scrolling space can be focused for arrow keys without an onPress.
events.length=0;
press(70,70);
keyEvent(24,true,false,false);
keyEvent(24,false,false,false);
assert.deepEqual(events,["press","scroll","scroll"]);
