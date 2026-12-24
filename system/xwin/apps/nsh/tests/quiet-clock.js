const assert=require("node:assert/strict");
for(const f of ["compiler","api","base","runtime"])require("../res/"+f+".js");
const direct=process.argv.includes("--direct");
let time=1000, submitted=0, pending=false, animation=2, rows;
Date.now=()=>time;
Object.assign(globalThis,{
  nativeXwinCommands:+direct,nativeXwinDirect:+direct,nativeXwinSparse:+direct,
  nativeSignal:()=>1,nativeTouch(){pending=true},nativeMeasure:()=>0,
  nativeXwinBegin(){},nativeXwinValue(){},nativeXwinEvent:()=>-1,nativeXwinMotion:1,
  nativeXwinStyle:cls=>({animation:cls==="ping"?2:animation,backgroundColor:0xff00ff00}),
  nativeLayout(w,h,list){return list.map(()=>[0,0,40,40]);},
  nativeXwinBatch(w,h,items,damage,count,stable,clock){
    if(direct) {
      assert(items.direct && items.cmd && !(0 in items));
      items=items.snapshot();
    }
    if(clock){
      assert(stable && count>items.length);
      assert.deepEqual(items.map(r=>r[0]),[1,2]);
    }
    submitted++;
    rows=items;
    return true;
  }
});
loadApp(`
  import {mount,View} from "nsh";
  import {Window} from "nsh/desktop";
  mount(()=><Window renderer="nsh-xwin"><View><View class="ping"/><View class={globalThis.otherClass||"other"}/></View></Window>);
`,"App.tsx");
function tick(t,expect) {
  time=t;
  pending=false;
  runTimers();
  assert.equal(pending,expect,String(t));
  if(pending)render(220,220);
}
render(220,220);
tick(1749,true);
tick(1750,true);
tick(1751,false);
tick(1999,false);
tick(2000,true);
assert.equal(rows[0][13].rects[0][21],1000);
tick(2750,true);
tick(2751,false);
tick(2650,true);
// Every other visible motion must keep running during a nearby Ping tail.
for(animation of [1,3,4]){
  globalThis.otherClass="motion"+animation;
  render(220,220);
  tick(2750,true);
  tick(2767,true);
}
animation=2;
globalThis.otherClass="last";
render(220,220);
// Let the C++ sampler own unsigned millisecond rollover. Never sleep
// based on a phase from a different 32-bit cycle.
tick(1000+2**32+480,true);
tick(1000+2**32+497,true);
tick(1000+2**32+514,true);
console.log("PING_CLOCK_OK",submitted);
