// Real TSX regions with deterministic native box and text metrics.
const assert=require("node:assert/strict");
for(const mod of ["compiler","api","base","runtime"])require("../res/"+mod+".js");
const direct=process.argv.includes("--direct");
let list,layouts=0,slots=[],delivered;
Object.assign(globalThis,{
  nativeXwinCommands:+direct,nativeXwinDirect:+direct,nativeXwinSparse:+direct,
  nativeSignal:()=>1,nativeTouch(){},nativeMeasure:(_,s)=>s.length*5,nativeLog(){},nativeIcon(){},
  nativeLayout(w,h,rows){
    layouts++;
    const narrow=rows[1][10]===41;
    // For this case the wrap pass changes its line composition but
    // converges on the exact same final box as the previous frame.
    const x=narrow?40:rows[1][10];
    return rows.map((r,i)=>i===0?[0,0,w,h]:
      narrow && i===3?[x,0,r[13]===20?40:30,60]:
      [i===1?0:x,0,i===1?x:Math.min(30,w-x),r[13]||20]);
  },
  nativeXwinValue(){},nativeXwinBegin(){},
  nativeXwinBatch(w,h,rows,damage,count){
    if(direct){
      assert(rows.direct && rows.cmd && !(0 in rows));
      const updates=rows.snapshot();
      rows=new Array(damage===null?updates.length:count).fill(null);
      for(const row of updates)rows[row[0]]=row;
    }
    delivered=rows;
    slots=rows.map((r,i)=>r||slots[i]);
    return true;
  },
  inspectGalleryFrame(rows){list=rows;}, ink:"#ff0000",radius:2,runs:0,slide:0
});
loadApp(`
import {View,Text,Canvas,signal,mount} from "nsh";
import {Window} from "nsh/desktop";
const counter=signal(0),width=signal(40);
globalThis.edit={counter,width};
function Dynamic(){
  if(counter()===6)return <View style={{width:width()}}><Text>extra</Text></View>;
  return <Text style={{width:width()}}>{counter()}</Text>;
}
function Fixed(){
  return <View style={{overflow:"hidden",translate:[0,{valueOf:()=>globalThis.slide}]}}>
    <Text>ABC DEF GHI</Text>
    <Canvas draw={c=>{globalThis.runs++;c.fillStyle=globalThis.ink;c.fillRect(1,2,3,4);c.arc(6,7,globalThis.radius,0,Math.PI);c.fill();}}/>
  </View>;
}
mount(()=><Window renderer="nsh-xwin"><View><Dynamic/><Fixed/></View></Window>);
`,"App.tsx");
const frame=(w=120)=>render(w,100);
frame();
const text=list[3], arc=list[4].arcs[0], oldIcon=slots[4][13].icon;
assert.equal(text.lines.length,3);
assert.equal(layouts,2);
for(let i=1;i<=3;i++){
  edit.counter.set(i);frame();
  assert(list.initialHit);
  assert.equal(list[3],text);
  assert.equal(text.lines.length,3);
  assert.equal(slots[4][13].icon,oldIcon);
  assert.equal(layouts,2);
  assert.deepEqual(delivered.filter(Boolean).map(r=>r[0]),[1]);
}
assert.equal(runs,4);
assert.equal(list[4].arcs[0],arc);
globalThis.ink="#0000ff";
edit.counter.set(4);frame();
assert.notDeepEqual(slots[4][13].icon,oldIcon);
assert.deepEqual(delivered.filter(Boolean).map(r=>r[0]),[1,4]);
const recolored=slots[4][13].icon;
globalThis.radius=4;
edit.counter.set(5);frame();
assert.notEqual(list[4].arcs[0],arc);
assert.notDeepEqual(slots[4][13].icon,recolored);
const oldBox=list[3].raw;
edit.width.set(41);frame();
assert.deepEqual(list[3].raw,oldBox);
assert.deepEqual(list[3].lines,["ABC DEF","GHI"]);
assert.deepEqual(slots[3][13].lines.map(l=>l[4]),list[3].lines);
edit.width.set(55);frame();
assert.equal(layouts,6);
assert.equal(slots[4][3],55);
assert.equal(slots[4][7],55);
assert.equal(list[3].box[0],55);
const before=JSON.stringify(slots);
frame();
assert.equal(JSON.stringify(slots),before);
frame(63);
assert.equal(list[4].visible[2],8);
// Grow and shrink one sibling without moving any pixels of the other.
// The native slot and parent change. Paint data stays shared, while
// custom canvas callbacks must read the latest ink even during a shift.
for(const value of [6,7,6,7]) {
  const prior=list.find(n=>n.label==="ABC DEF GHI");
  const old=slots[prior.id],icon=slots[prior.id+1][13].icon;
  globalThis.ink=value===6?"#bb3344":"#ddeeff";
  edit.counter.set(value);
  frame(63);
  const i=value===6?4:3;
  assert.equal(list[i],prior);
  assert.equal(slots[i][13],old[13]);
  assert.deepEqual(slots[i].slice(0,2),[i,i-1]);
  assert.deepEqual(slots[i+1].slice(0,2),[i+1,i-1]);
  assert.notDeepEqual(slots[i+1][13].icon,icon);
  const shifted=JSON.stringify(slots);
  frame(63);
  assert.equal(JSON.stringify(slots),shifted);
}
// Even without a new component instance, changed transforms must
// invalidate descendants before the next hit test and draw.
for(const dy of [9,0]) {
  globalThis.slide=dy;
  edit.counter.set(10+dy);
  frame(63);
  assert.equal(slots[3][4],dy);
  assert.equal(slots[3][8],dy);
  assert.equal(slots[4][4],dy);
  const moved=JSON.stringify(slots);
  frame(63);
  assert.equal(JSON.stringify(slots),moved);
}
console.log("Retained wrap passes, canvas callbacks, geometry and clipping OK");
