// Replay a mounted TSX window with a mocked Style::resolve boundary. The
// native utility decoder itself is tested by libwidget++.
const assert=require("node:assert/strict");
for(const module of ["compiler","api","base","runtime"])require("../res/"+module+".js");
let calls=[],slots=[],layout=[],updates=0;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){updates++},nativeMeasure:(_,text)=>text.length*5,
  nativeXwinBegin(){},nativeXwinValue(){},nativeXwinEvent:()=>2,
  nativeLayout(w,h,rows){
    layout=rows;
    return rows.map((_,i)=>i===0?[0,0,w,h]:[0,40*(i-1),100,40]);
  },
  nativeXwinStyle(tokens,flags,width){
    calls.push([tokens,flags,width]);
    if(tokens==="grid grid-cols-2 gap-2")return {gridColumns:2,gap:8};
    if(tokens==="bg-linear-to-r from-white to-black")
      return {gradient:0,from:0xffffffff,to:flags&16?0xff333333:0xff000000,via:0xff444444};
    return Object.freeze({backgroundColor:0xff000000+flags,color:0xff222222,
      paddingTop:8,paddingLeft:8,paddingBottom:8,paddingRight:8,width:width>=640?150:100});
  },
  nativeXwinBatch(w,h,rows){
    slots=rows.map((r,id)=>r||slots[id]);return true;
  }
});
loadApp(`
  import {mount,View,Text,Input,setColorScheme} from "nsh";
  import {Window} from "nsh/desktop";
  globalThis.setScheme=setColorScheme;
  mount(()=><Window renderer="nsh-xwin"><View>
    <Text className="p-2 hover:bg-blue-500 active:bg-blue-700 sm:w-36"
          style={[{padding:0},{color:"#334455"}]}>Hello</Text>
    <Input class="p-2 focus:bg-blue-300"/>
    <Text disabled class="disabled:bg-gray-500">Disabled</Text>
    <View class="bg-linear-to-r from-white to-black"/>
    <View class="grid grid-cols-2 gap-2"><Text>A</Text><Text>B</Text></View>
  </View></Window>);
`,"App.tsx");
const frame=(w=320)=>render(w,240);
const flags=i=>slots[i][13].rects[0][5]&255;
frame();
assert.equal(calls.length,5);
assert.deepEqual(layout[1].slice(6,10),[0,0,0,0]);
assert.deepEqual(layout[2].slice(6,10),[8,8,8,8]);
assert.equal(slots[1][13].lines[0][3]>>>0,0xff334455);
assert.equal(flags(3),8);
assert.equal(layout[5][1],-2);
assert.equal(layout[5][5],8);
assert.equal(layout[6][0],5);
assert.equal(layout[7][0],5);
assert.deepEqual(slots[4][13].rects[0].slice(5),[0xffffffff,0xff000000,0,0xff444444]);
frame();
assert.equal(calls.length,5);
hoverAt(10,10);frame();assert.equal(flags(1),1);
dragAt(10,10,0);frame();assert.equal(flags(1),3);
dragAt(10,10,2);hoverAt(101,80);frame();assert.equal(flags(1),0);
press(15,45);frame();assert.equal(flags(2),4);
setScheme("dark");frame();
assert.equal(slots[4][13].rects[0][6],0xff333333);
frame(720);
assert.equal(flags(2),20);
assert.equal(flags(3),24);
assert.equal(layout[1][10],150);
assert(updates>0);
