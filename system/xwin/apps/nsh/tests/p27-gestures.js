// Exercise the real NSH runtime with fixed test geometry. QMP verifies
// Widget++ hit testing independently with a physical pointer.
const assert=require("node:assert/strict");
const boxes=[[0,0,200,200],[0,0,200,100],[0,0,200,500],
  [0,0,200,50],[0,0,32,32],[0,50,200,50]];
let next=0,offset,icon;
const events=[];
Object.assign(globalThis,{
  nativeWayland:true,nativeSignal:()=>1,nativeTouch(){},nativeDesktop(){},nativeClip(){},nativeIcon(...args){icon=args;},
  nativeAdd:()=>next++,nativeBox:id=>boxes[id],nativeCompute(){next=0;},
  nativeXwinBegin(){},nativeXwinEnd(){},nativeXwinNode(id,parent,type,...args){
    args[10].custom?.();
    if(type==="Scroll")offset=args[10].offset;
    if(args[10].icon)icon=args[10].icon;
  },
  nativeXwinEvent(kind,x,y,phase){
    if(kind==="scroll")return 1;
    if(kind==="drag")return phase===0?3:5;
    return -1;
  },
  record:(kind,value)=>events.push([kind,value])
});
for(const file of ["compiler","api","desktop","runtime"])require("../res/"+file+".js");
loadApp(`
  import {View,Image,NativeScrollView,mount} from "nsh";
  import {Window} from "nsh/desktop";
  mount(()=><Window renderer="nsh-xwin"><View>
    <NativeScrollView><View>
      <View dragValue="/home/misa/example.png"
        onLongPress={e=>record("hold",e.pageY)} onContextMenu={e=>record("menu",e.x)}>
        <Image fileThumbnail={2} src="/home/misa/example.png"/>
      </View>
      <View onDrop={e=>record("drop",e.value)} />
    </View></NativeScrollView>
  </View></Window>);
`,"FileGestures.tsx");
const frame=()=>render(200,200);
frame();
assert.deepEqual(icon.slice(-1),["nsh-thumbnail:2:/home/misa/example.png"]);
nshGesture(4,12,10,0,0);
dragAt(10,20,3);
nshGesture(1,10,20,0,0);
dragAt(10,76,2);
assert.deepEqual(events,[["menu",12],["hold",20]]);
// Both a direct pointer drop and a sideways touch drag allow a folder drop.
dragAt(10,20,0);dragAt(10,76,1);dragAt(10,76,2);
dragAt(10,20,3);dragAt(32,20,1);dragAt(32,76,2);
assert.deepEqual(events.slice(2),Array(2).fill(["drop","/home/misa/example.png"]));
// Vertical touch in a long list scrolls, without submitting a transfer.
dragAt(10,45,3);dragAt(10,15,1);dragAt(10,15,2);
frame();
assert.equal(offset,30);
assert.equal(events.length,4);
console.log("PASS P27 retained thumbnail, context, long-press, pointer drop, sideways touch drop and vertical touch scroll");
