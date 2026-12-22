// Reconstruct the actual TSX updates from command words alone. Compare
// against the legacy descriptor for each slot while both are observable.
const assert=require("node:assert/strict");
for(const f of ["compiler","api","base","runtime"])require("../res/"+f+".js");
let slots=[],calls=0,buffer,refs,last,miss=false,full=0;
function decode(w,h,items,damage,count) {
  if(!globalThis.nativeXwinCommands) {
    assert(!items.cmd && !items.refs);
    return true;
  }
  assert(items.cmd instanceof ArrayBuffer);
  if(calls++) {
    assert.equal(buffer,items.cmd);
    assert.equal(refs,items.refs);
  }
  buffer=items.cmd;
  refs=items.refs;
  const words=new Int32Array(buffer);
  assert.equal(words[0],0x4e534801);
  assert.equal(words[2],items.length);
  let p=4,r=0;
  if(!damage){slots=[];full++;}
  last=[];
  for(const row of items) {
    const id=words[p++],mask=words[p++];
    assert.equal(row[0],id);
    if(!slots[id])assert.equal(mask&0x7ffe,0x7ffe);
    const copy=slots[id]?.slice()||[id];
    for(let j=1;j<=14;j++)
      if(mask&(1<<j))copy[j]=j===2||j>=12?refs[r++]:words[p++];
    if(mask&0x8000) {
      const paint=copy[13];
      assert.equal(words[p++],paint.rects.length);
      assert.equal(words[p++],paint.lines.length);
      for(const rect of paint.rects){
        assert.equal(words[p++],rect.length);
        for(const n of rect)assert.equal(words[p++],n|0);
      }
      for(const line of paint.lines) {
        for(let k=0;k<4;k++)assert.equal(words[p++],line[k]|0);
        assert.equal(refs[r++],line[4]);
      }
    }
    assert.deepEqual(copy,row);
    slots[id]=copy;
    last.push(mask);
  }
  assert.equal(p,words[1]);
  assert.equal(r,words[3]);
  slots.length=count??items.length;
  if(miss){miss=false;return false;}
  return true;
}
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeMeasure:(_,t)=>t.length*5,
  nativeLayout(w,h,rows){return rows.map((_,i)=>[0,i*20,100,20]);},
  nativeXwinBegin(){},nativeXwinEvent(){},nativeXwinValue(){},nativeXwinBatch:decode,nativeXwinSparse:1,nativeXwinCommands:1,
  title:"甲乙",extra:true
});
loadApp(`
  import {View,Text,mount} from "nsh";
  import {Window} from "nsh/desktop";
  mount(()=><Window renderer="nsh-xwin"><View style={{backgroundColor:0xff102030}}>
    <Text>{globalThis.title}</Text>
    {globalThis.extra && <Text>last</Text>}
  </View></Window>);
`,"App.tsx");
function frame(){
  render(120,120);
  assert.equal(refs.length,0);
}
frame();
assert.equal(full,1);
assert(last.some(mask=>mask&0x8000));
frame();
assert.deepEqual(last,[]);
title="中文";
frame();
assert.equal(last.length,1);
assert.equal(last[0]&0x7ffe,0x3000);
extra=false;
frame();
assert(!slots.some(row=>row[12]==="last"));
extra=true;
frame();
assert(slots.some(row=>row[12]==="last"));
miss=true;
frame();
assert.equal(full,2);
nativeXwinCommands=0;
frame();
assert.equal(calls,7);
