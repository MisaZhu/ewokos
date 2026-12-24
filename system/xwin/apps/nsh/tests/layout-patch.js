// Patch transport oracle. Reconstruct only from submitted records, then
// compare all resulting retained geometry with a fresh layout every frame.
const assert=require("node:assert/strict");
for(const file of ["compiler","api","base","desktop","runtime"])require("../res/"+file+".js");
let nodes, reject=false, calls=[], stages=[], scroll=0;
const layout=(w,h,rows)=>rows.map((r,i)=>{
  if(!i)return [0,0,w,h];
  // Width can change a sibling's position even if it wasn't resubmitted.
  const width=i===2 && rows[1][10]>=100?90:r[10]||30;
  return [i===1?0:rows[1][10],0,width,r[11]||r[13]||20];
});
Object.assign(globalThis,{
  nativeLog(){},nativeIcon(){},nativeSignal:()=>1,nativeTouch(){},nativeMeasure:(_,s)=>s.length*6,
  inspectGalleryFrame(rows){nodes=rows;},inspectSecondaryFrame(win,rows){nodes=rows;},
  nativeXwinBegin(){},nativeXwinBatch(){return true;},nativeXwinValue(){},
  nativeDesktop:cmd=>cmd==="display"?[0,0,800,600]:true,
  nativeXwinEvent:()=>0,nativeXwinScroll:()=>scroll,
  nativeLayout(){throw Error("unexpected legacy layout");},
  nativeLayoutPatch(w,h,pass,count,full,delta){
    const changes=[];
    if(Array.isArray(delta)) {
      for(let j=0;j<delta.length;j+=3)changes.push(delta.slice(j,j+3));
    } else {
      assert(delta instanceof Float64Array);
      for(let j=0;j<delta.length;j+=31)
        changes.push([delta[j],delta[j+1],Array.from(delta.slice(j+2,j+31))]);
    }
    calls.push({pass,count,full,changes});
    if(reject){reject=false;stages[pass]=null;return false;}
    const old=full?{rows:[],keys:[],boxes:[]}:stages[pass];
    const keys=old.keys.slice(0,count),rows=old.rows.slice(0,count);
    for(const [i,key,row] of changes){keys[i]=key;rows[i]=row.slice();}
    assert.equal(new Set(keys).size,count);
    assert(keys.every(k=>k>0));
    const boxes=layout(w,h,rows), result=[];
    for(const [i,b] of boxes.entries())
      if(old.keys[i]!==keys[i] || b.some((v,j)=>v!==old.boxes[i][j]))result.push(i,...b);
    stages[pass]={keys,boxes,rows};
    return result;
  }
});
loadApp(`
 import {mount,View,Text,signal,Scroll} from "nsh";
 import {Window} from "nsh/desktop";
 const width=signal(41), ids=signal([10,20,30]), label=signal("long text abc");
 globalThis.state={width,ids,label};
 globalThis.openPanel=()=>Window.open(()=><Scroll><View style={{height:320}}/></Scroll>,{renderer:"nsh-xwin"});
 function Width(){return <View style={{width:width()}}/>;}
 function Row(p){return <View style={{width:p.n}}/>;}
 function Rows(){return <View>{ids().map(n=><Row key={n} n={n}/>)}</View>;}
 mount(()=><Window renderer="nsh-xwin"><View><Width/><Text>{label()}</Text><Rows/></View></Window>);
`,"App.tsx");
function frame(w=400){
  calls=[];
  render(w,200);
  assert.deepEqual(nodes.map(n=>n.raw),layout(w,200,nodes.map(n=>n.args)));
  return nodes.slice(4).map(n=>n.layoutKey);
}
const [a,b,c]=frame();
assert.deepEqual(calls.map(x=>[x.pass,x.full]),[[0,true],[1,true]]);
state.width.set(42); frame();
assert.deepEqual(calls.map(x=>x.changes.length),[1,1]);
state.width.set(41); frame(); assert.equal(calls.length,0); // alternate JS snapshot
state.width.set(43); frame(); assert.deepEqual(calls.map(x=>x.changes.length),[1,1]);
reject=true;
state.width.set(44); frame();
assert.deepEqual(calls.map(x=>x.full),[false,true,false]);
state.ids.set([35,30,10,20]);
assert.deepEqual(frame().slice(1),[c,a,b]);
state.ids.set([35,30,10]);
assert.deepEqual(frame().slice(1),[c,a]);
assert.deepEqual(calls.map(x=>x.changes.length),[0,0]);
frame(360);assert.deepEqual(calls.map(x=>x.changes.length),[0,0]);
state.ids.set(Array.from({length:80},(_,i)=>i+1));frame();
assert(calls.every(x=>x.changes.length>64));
// Exercise dense/reference transport after sparse updates, then switch
// back to local patches and compare with the same independent layout.
let compared=0;
const densePasses=[];
globalThis.nativeLayoutSameRows=(a,b)=>{
  compared++;
  return a.every((r,i)=>r.every((v,k)=>v===b[i][k]));
};
globalThis.nativeLayoutDense=(w,h,pass,keys,rows,base)=>{
  densePasses.push(pass);
  const changes=[];
  for(const [i,r] of rows.entries()) {
    if(!base || keys[i]!==base.keys[i] || r.some((v,k)=>v!==base.rows[i][k]))
      changes.push(i,keys[i],r);
  }
  const out=nativeLayoutPatch(w,h,pass,keys.length,!base,changes);
  if(!out)return false;
  const boxes=stages[pass].boxes;
  Object.defineProperties(boxes,{numeric:{value:true},submitted:{value:changes.length/3},
    changed:{value:out.length/5}});
  if(!pass && base && changes.length<=64*3)
    Object.defineProperty(boxes,"inputSlots",{value:changes.filter((_,i)=>!(i%3))});
  return boxes;
};
state.ids.set(Array.from({length:82},(_,i)=>82-i));frame();
// A large replay that changes one keyed row needs just one dense scan.
// The second pass gets that row from pass 0, plus any reflow changes.
densePasses.length=0;
state.ids.set(Array.from({length:82},(_,i)=>i===10?172:82-i));frame();
assert.deepEqual(densePasses,[0]);
assert.deepEqual(calls.map(x=>[x.pass,x.changes.length]),[[0,1],[1,1]]);
frame();assert(compared>0);assert.equal(calls.length,0);
state.width.set(48);frame();assert.deepEqual(calls.map(x=>x.changes.length),[1,1]);
let matched=0;
globalThis.nativeLayoutMatchNodes=(items,rows,keys)=>{
  if(!items.every((node,i)=>node.args.every((v,k)=>v===rows[i][k])))return 0;
  matched++;
  return keys && items.every((node,i)=>node.layoutKey===keys[i])?2:1;
};
const many=state.ids();
state.ids.set(many.slice(0,-1));frame();
state.ids.set(many);frame();assert.equal(calls.length,0);assert(matched>0);
// The same measured width may wrap to a different height, or stop
// wrapping entirely. Never substitute stale text or the paired boxes.
state.label.set("aaa bb ccc dd");frame();
assert.deepEqual(nodes[2].lines,["aaa","bb","ccc","dd"]);
assert.equal(nodes[2].raw[3],80);
state.label.set("abcdefghijklm");frame();
assert.deepEqual(nodes[2].lines,["abcd…"]);
assert.equal(nodes[2].raw[3],20);
state.label.set("long text abc");frame();
assert.equal(nodes[2].raw[3],60);
reject=true;
state.ids.set([11,12]);frame();assert.deepEqual(calls.map(x=>x.full),[false,true,false]);

// Recycle a native window number twice. Closing the active panel must
// discard only that panel's snapshots. Plain scrolling bypasses Taffy.
const main=stages;
for(let i=0;i<2;i++) {
  openPanel();desktopEvent(1,0);stages=[];
  frame();assert.deepEqual(calls.map(x=>x.full),[true]);
  const child=nodes[1];
  scroll=23+i;
  assert.equal(scrollAt(10,10,scroll),1);
  frame();assert.equal(calls.length,0);assert.equal(nodes[1],child);
  assert.equal(nodes[1].box[1],-scroll);
  desktopEvent(1,1);stages=main;
  state.width.set(50+i);frame();
  assert.deepEqual(calls.map(x=>x.changes.length),[1,1]);
}
// Combine viewport resizes, list edits and changes in an external
// sibling's available width. The wrap pass disappears and returns as
// the same text alternates between one and three lines.
const widths=[50,100,150,99,44,100,100,44,150];
for(let i=0;i<1000;i++) {
  const width=widths[i%widths.length];
  state.width.set(width);
  if(i%11===0)state.ids.set(Array.from({length:i%120},(_,j)=>(i+j)%120));
  frame(i%7===0?360:400);
  assert.deepEqual(nodes[2].lines,width>=100?["long text abc"]:["long","text","abc"]);
  assert.equal(nodes[2].raw[3],width>=100?20:60);
}
console.log("LAYOUT_PATCH_OK");
