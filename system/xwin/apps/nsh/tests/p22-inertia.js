// Feed a deterministic clock into the NSH wrapper. NativeSurface::Viewport
// arithmetic (including clamping at the document ends) is tested separately.
const assert=require("node:assert/strict");
let next=0,now=100,offset,coasts=0;
Date.now=()=>now;
for(const file of ["compiler","api","desktop","runtime"])require("../res/"+file+".js");
const boxes=[[0,0,200,200],[0,0,200,100],[0,0,200,500]];
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeDesktop(){},nativeClip(){},
  nativeAdd:()=>next++,nativeBox:id=>boxes[id],nativeCompute(){next=0;},
  nativeXwinBegin(){},nativeXwinEnd(){},
  nativeXwinNode(id,parent,type,...args){if(type==="Scroll")offset=args[10].offset;},
  nativeXwinEvent(kind){return kind==="scroll"?1:-1;},
  nativeCoast(y,limit,velocity,elapsed){
    assert.equal(limit,400);
    assert.equal(elapsed,16);
    assert.equal(velocity,1000);
    coasts++;
    return [y+16,920];
  }
});
loadApp(`
  import {View,NativeScrollView,mount} from "nsh";
  import {Window} from "nsh/desktop";
  mount(()=><Window renderer="nsh-xwin"><View>
    <NativeScrollView><View/></NativeScrollView>
  </View></Window>);
`,"Momentum.tsx");
function frame(y){render(200,200);assert.equal(offset,y);}
frame(0);
dragAt(10,90,0);
now+=20;
dragAt(10,70,1);
dragAt(10,70,2);
frame(20);
now+=16;
runTimers();
frame(36);
dragAt(10,70,0);
now+=16;
runTimers();
frame(36);
assert.equal(coasts,1);
console.log("PASS native scroll deceleration scheduling and cancellation");
