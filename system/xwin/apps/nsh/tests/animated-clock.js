const assert=require("node:assert/strict");
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
let time=1000, repaint=0, layouts=0, boxes=[];
Date.now=()=>time;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){repaint++},nativeMeasure:()=>0,
  nativeXwinBegin(){},nativeXwinValue(){},nativeXwinEvent:()=>-1,
  nativeLayout(){throw Error("unexpected legacy layout");},
  nativeLayoutPatch(w,h,pass,count,full){
    layouts++;
    assert.deepEqual([pass,count,full],[0,4,true]);
    return [0,0,0,220,220, 1,10,10,180,180, 2,95,5,10,10, 3,40,40,120,120];
  },
  nativeXwinBatch(w,h,rows){boxes=rows.map((r,i)=>r||boxes[i]);return true;},frames:0
});
loadApp(`
  import {mount,View,Animated,createAnimatedValue,cleanup} from "nsh";
  import {Window} from "nsh/desktop";
  function Hero(){
    globalThis.frames++;
    const spin=createAnimatedValue(0);
    const all=Animated.parallel([Animated.loop(Animated.timing(spin,{toValue:360,duration:3200}))]);
    all.start(); cleanup(()=>all.stop());
    return <View><View style={{rotate:spin,borderRadius:90,borderColor:"#fff",borderWidth:1}}>
      <View style={{backgroundColor:"#ff0000"}}/>
    </View><View style={{opacity:spin.div(360),scale:spin.div(360),borderColor:"#ffffff",borderWidth:1}}/></View>
  }
  mount(()=><Window renderer="nsh-xwin"><Hero/></Window>);
`,"App.tsx");
function frame(){render(220,220);}
const rect=i=>boxes[i][13].rects[0];
frame();
assert.equal(layouts,1);
time+=800;runTimers();frame();
assert.equal(layouts,1);
assert.equal(globalThis.frames,1);
assert.equal(rect(1)[22],90);
assert.equal(rect(2)[24],90);
assert.equal(rect(2)[25],90);
assert.equal(rect(3)[23],25);
assert.equal(rect(3)[7]>>>24,64);
frame();time+=1600;runTimers();frame();
assert.equal(globalThis.frames,2);
assert.equal(rect(1)[22],270);
// The host may deliver one late tick followed by a shorter interval.
// Process both without re-running the component or dropping the short tick.
const count=repaint;
for(const step of [19,14,17,17,16,16]) {
  const prior=rect(1)[22];
  time+=step;runTimers();frame();
  assert.notEqual(rect(1)[22],prior);
}
assert.equal(repaint,count+6);
assert.equal(globalThis.frames,2);
assert.equal(layouts,1,"paint-only ticks must not submit another layout");
