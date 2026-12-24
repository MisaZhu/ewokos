const assert=require("node:assert/strict");
delete globalThis.setInterval;
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
let time=1000, repaint=0, motion=false, boxes=[];
Date.now=()=>time;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){repaint++},nativeMeasure:()=>0,
  nativeXwinBegin(){},nativeXwinValue(){},nativeXwinEvent:()=>0,
  nativeXwinStyle:()=>({animation:1,backgroundColor:0xff00ff00}),
  nativeLayout(w,h,rows){return rows.map((_,i)=>[[0,0,220,220],[0,0,20,20],[0,280,80,40]][i]);},
  nativeXwinBatch(w,h,rows,damage,clock){
    motion=!!clock;
    if(motion)assert.deepEqual(rows.filter(Boolean).map(r=>r[0]),[1]);
    boxes=rows.map((r,i)=>r||boxes[i]);return true;
  },
  frames:0
});
loadApp(`
  import {mount,View,Scroll,Text,signal} from "nsh";
  import {Window} from "nsh/desktop";
  function Ticker(){
    globalThis.frames++;
    const count=signal(0);
    setInterval(()=>count.set(count()+1),100);
    return <Text>{count()}</Text>;
  }
  mount(()=><Window renderer="nsh-xwin"><Scroll><View class="anim"/><Ticker/></Scroll></Window>);
`,"App.tsx");
function frame(){render(220,220);}
frame();
assert(!motion);
time+=100;runTimers();frame();
assert(motion);
assert.equal(globalThis.frames,1);
assert.equal(scrollAt(10,10,100),1);
frame();
assert(!motion);
assert.equal(boxes[2][12],"1");
time+=100;runTimers();frame();
assert(!motion);
assert.equal(boxes[2][12],"2");
