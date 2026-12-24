// Real TSX and desktop runtime, recording the same nativeFrame ABI as C.
const assert=require("node:assert/strict");
for(const f of ["compiler","api","base","desktop","runtime"])require("../res/"+f+".js");
const requests=[];
let touches=0,time=100,rows,layouts=0;
Date.now=()=>time;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){touches++;},nativeMeasure:(_,s)=>s.length*5,nativeLog(){},
  nativeFrame:(index,flags)=>requests.push([index,flags]),
  nativeDesktop(cmd){return cmd==="display"?[0,0,900,600]:true;},
  nativeLayout(w,h,items){
    layouts++;
    return items.map((r,i)=>i===0?[0,0,w,h]:i===1?[0,0,100,100]:[0,0,60,30]);
  },
  nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeXwinStyle:()=>({animation:1,backgroundColor:0xff00ff00}),
  inspectGalleryFrame(nodes){rows=nodes;}
});
loadApp(`
import {Window,Tray} from "nsh/desktop";
import {Text,View,mount,signal,ScrollView,computed} from "nsh";
const a=signal(1),b=signal(2),c=signal(3),shared=signal(4);
function Popup(){
  const x=computed(()=>b()+shared());
  return <View><Text>{x()}</Text><View class="spin"/></View>;
}
function Zoom(){
  return <ScrollView maximumZoomScale={3} ref={ref=>globalThis.viewport=ref}><Text>Tile</Text></ScrollView>;
}
function App(){return <View><Zoom/><Text>{a()+shared()}</Text></View>;}
globalThis.data={a,b,c,shared,open:()=>Window.open(Popup,{renderer:"nsh-xwin"}),tray:Tray};
mount(()=><Window renderer="nsh-xwin"><App/></Window>);
`,"App.tsx");
const frame=(id=0)=>{desktopEvent(id,0);render(240,240);requests.length=0;};
const check=(...expected)=>assert.deepEqual(requests.splice(0).sort(),expected.sort());
frame();
const before=touches;
data.c.set(3);check();
data.c.set(9);check([0,16]);
assert.equal(touches,before);
const initial=layouts;
const originalBox=[...rows[2].box],originalClip=[...rows[2].visible];
for(let i=0;i<12;i++){
  const scale=i%2?1:3;
  viewport.zoomTo({scale,x:0,y:0});
  check([0,4]);frame();
  assert.equal(rows[2].box[2],60*scale);
  assert.equal(rows[2].visible[2],Math.min(100,60*scale));
  if(scale===1){
    assert.deepEqual(rows[2].box,originalBox);
    assert.deepEqual(rows[2].visible,originalClip);
  }
  assert.equal(layouts,initial);
}
data.open();frame(1);frame();
data.b.set(3);check([1,1]);frame(1);
data.a.set(2);check([0,1]);frame();
data.shared.set(5);check([0,1],[1,1]);frame(1);frame();
time+=16;runTimers();check([1,4]);
frame(1);desktopEvent(1,1);requests.length=0;
time+=16;runTimers();check();
data.b.set(6);check([0,16]);
data.tray.set({tooltip:"tray"});requests.length=0;
data.tray.set({tooltip:"new"});check([1,1],[0,16]);
console.log("Frame routing, popup ticks, tray renewal and retained zoom OK");
