// Preserve the native hit-test boundary and xserverd's UP followed by CLICK.
const assert=require("node:assert/strict");
for(const file of ["compiler","api","desktop","runtime"])require("../res/"+file+".js");
const boxes=[[0,0,200,200],[0,0,200,100],[0,0,200,160]];
let offset,clicks=0,next=0;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeDesktop(){},nativeClip(){},
  nativeAdd:()=>next++,nativeBox:id=>boxes[id],nativeCompute(){next=0;},
  nativeXwinBegin(){},nativeXwinEnd(){},
  nativeXwinNode(id,parent,type,...args){if(type==="Scroll")offset=args[10].offset;},
  nativeXwinEvent(kind){return kind==="scroll"?1:kind==="press"?2:-1;},
  nativeXwinScroll:()=>23,clicked:()=>clicks++
});
loadApp(`
  import {View,Button,ScrollView,mount} from "nsh";
  import {Window} from "nsh/desktop";
  mount(()=><Window renderer="nsh-xwin"><View>
    <ScrollView touchScroll={true}><Button onPress={clicked}/></ScrollView>
  </View></Window>);
`,"TouchScroll.tsx");

function frame(expected){render(200,200);assert.equal(offset,expected);}
frame(0);
dragAt(10,90,0);dragAt(10,70,1);dragAt(10,70,2);press(10,70);
frame(20);
assert.equal(clicks,0); // A 20px drag is inside the 22px touch click tolerance.
dragAt(10,90,0);dragAt(10,5,1);frame(60);
dragAt(10,70,2);frame(0); // Reverse at the clamp, no synthetic click.
dragAt(10,74,0);dragAt(10,70,2);press(10,70);
assert.equal(clicks,1); // Same release position in a fresh gesture.
dragAt(10,90,0);dragAt(10,70,1);dragAt(10,90,2);
frame(0); // Both moves before one repaint.
scrollAt(10,70,40);frame(23);
