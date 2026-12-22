// The real matcher and animation math run in Widget++. Test that the bridge
// forwards actual mounted siblings (including components), retains styles and
// requests frame ticks only for live animations or color transitions.
const assert=require("node:assert/strict");
for(const file of ["compiler","api","base","runtime"])require("../res/"+file+".js");
let time=1000, repaint=0, selects=0, boxes=[], seen=[];
Date.now=()=>time;
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){repaint++},nativeMeasure:()=>0,
  nativeXwinBegin(){},nativeXwinValue(){},nativeXwinEvent:()=>-1,
  nativeLayout(w,h,rows){return rows.map((_,i)=>[10,10+i*20,100,20]);},
  nativeXwinSelect(rules,rows){
    ++selects;
    const e=rows.at(-1);
    if(e[1]==="b" && e[4]===2 && e[5]===2 && rows[e[7]][1]==="a")return "matched "+e[2];
    return e[2];
  },
  nativeXwinStyle(tokens,flags){
    seen.push([tokens,flags]);
    if(tokens.includes("active-color"))return {backgroundColor:0xff00ff00,duration:100};
    if(tokens.includes("normal-color"))return {backgroundColor:0xff0000ff,duration:100};
    return tokens.includes("matched")?{backgroundColor:0xff101010,shadow:4,animation:1}:{};
  },
  nativeXwinBatch(w,h,rows){boxes=rows.map((r,i)=>r||boxes[i]);return true;}
});
loadApp(`
  import {mount,View} from "nsh";
  import {Window} from "nsh/desktop";
  function Items(){return [<View id="a" class={globalThis.alt?"active-color":"normal-color"}/>,
    <View id="b" class="last:bg-blue-600"/>];}
  mount(()=><Window renderer="nsh-xwin"><View styleSheet={{"#a + #b:last-child":"matched"}}><Items/></View></Window>);
`,"App.tsx");
function frame(){render(220,160);}
const rect=i=>boxes[i][13].rects[0];
frame();
assert(seen.some(([t,s])=>t.includes("matched") && (s&64) && (s&256)));
assert.equal(rect(2)[14],4);
assert.equal(rect(2)[20],1);
const initial=selects;
time+=20;runTimers();frame();
assert(repaint>0);
assert.equal(rect(2)[21],20);
assert.equal(selects,initial);
globalThis.alt=true;frame();
assert.equal(rect(1)[5]>>>0,0xff0000ff);
time+=50;frame();
assert.equal(rect(1)[5]>>>0,0xff008080);
time+=50;frame();
assert.equal(rect(1)[5]>>>0,0xff00ff00);
