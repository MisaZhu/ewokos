// Native calls are mocked at the transaction boundary. Exercise real TSX,
// component replays, Taffy input caching, and per-slot widget differences.
const assert=require("node:assert/strict");
for(const module of ["compiler","api","base","runtime"])require("../res/"+module+".js");
let next,layouts=0,batches=[],direct=0,legacy=0,slots=[],reject=false;
const box=(a,w,h)=>[a[23]===-32768?0:a[23],a[25]===-32768?0:a[25],a[10]||w,a[11]||h];
Object.assign(globalThis,{
  nativeSignal:()=>1,nativeTouch(){},nativeMeasure:(_,t)=>t.length*5,
  nativeAdd:()=>next++,nativeCompute(){},nativeBox:()=>[0,0,100,100],
  nativeLayout(w,h,rows){layouts++;return rows.map(a=>box(a,w,h));},
  nativeText(){legacy++},nativeRect(){},nativeIcon(){},nativeClip(){},
  nativeXwinValue:()=>true,nativeXwinEvent:()=>1,
  nativeXwinBegin(){direct++;slots=[];},
  nativeXwinNode(...args){slots.push(args);args[13]?.custom?.();},
  nativeXwinEnd(){},
  nativeXwinBatch(w,h,items,dirty){
    batches.push({w,h,items,dirty});
    if(reject){reject=false;return false;}
    if(dirty===null)assert(items.every(Boolean));
    slots=items.map((row,id)=>row||slots[id]);
    assert(slots.every((row,i)=>row[0]===i));
    return true;
  },
  title:"ABC",offset:4,extra:true,custom:false,videoFrames:0,
  nativeVideo(){videoFrames++;return true;}
});
loadApp(`
  import {View,Text,Canvas,Image,mount} from "nsh";
  import {Switch} from "nsh/base";
  import {Window} from "nsh/desktop";
  const Video="Video";
  mount(()=><Window renderer="nsh-xwin"><View>
    <Switch checked={false} onChange={()=>{}}/>
    <Text style={{position:"absolute",left:globalThis.offset}}>{globalThis.title}</Text>
    <Image src="/apps/nsh/res/gallery/star.svg"/>
    {globalThis.extra && <Text>last</Text>}
    {globalThis.custom && <Video frame={0}/>}
  </View></Window>);
`,"App.tsx");
function frame(width=120){next=0;render(width,120);return batches.at(-1);}
const first=frame();
assert.equal(first.dirty,null);
assert.equal(layouts,1);
assert.equal(first.items.find(r=>r[2]==="Image")[13].icon[5],"/apps/nsh/res/gallery/star.svg");
assert(frame().items.every(r=>r===null));
assert.equal(layouts,1);
title="XYZ";
assert.deepEqual(frame().items.filter(Boolean).map(r=>r[12]),["XYZ"]);
assert.equal(layouts,1);
press(4,4); // A controlled Switch rejected the native change.
assert.deepEqual(frame().items.filter(Boolean).map(r=>r[2]),["SwitchButton"]);
offset=8;
assert.equal(frame().items.filter(Boolean)[0][3],8);
assert.equal(layouts,2);
offset=4;
assert.equal(frame().items.filter(Boolean)[0][3],4);
offset=8;
assert.equal(frame().items.filter(Boolean)[0][3],8);
assert.equal(layouts,2); // two exact layouts, no extra Taffy bridge calls
extra=false;
assert.equal(frame().items.length,first.items.length-1);
assert(slots.every(r=>r[12]!=="last"));
assert.equal(frame(180).dirty,null);
reject=true;
frame(180);
assert.deepEqual(batches.slice(-2).map(b=>b.dirty),[[],null]);
custom=true;frame();
assert.equal(direct,1);
assert.equal(videoFrames,1);
custom=false;
assert.equal(frame().dirty,null);
globalThis.__nshTestRenderer="full";frame();
assert.equal(direct,2);
globalThis.__nshTestRenderer="legacy";frame();
assert.equal(direct,2);
assert(legacy>0);
delete globalThis.__nshTestRenderer;
assert.equal(frame().dirty,null);

// A mixed-capability host borrows the current surface painter. No prior
// frame or callback is retained in the descriptive widget tuples.
globalThis.nativeXwinSparse=globalThis.nativeXwinSurfaces=1;
let live=0;
globalThis.nativeXwinBatch=(w,h,items,dirty,...tail)=>{
  const painter=tail.at(-1);
  if(custom) {
    assert.equal(typeof painter,"function");
    const surfaces=items.filter(row=>row[11]&128);
    assert.deepEqual(surfaces.map(row=>row[2]),["Video"]);
    assert.equal(surfaces[0][13].custom,undefined);
    painter(surfaces[0][0]);
    live++;
  }
  batches.push({w,h,items,dirty});
  return true;
};
custom=true;
frame();
assert.deepEqual(frame().items.map(r=>r[2]),["Video"]);
assert.equal(live,2);
assert.equal(videoFrames,3);
custom=false;
frame();
assert.equal(direct,2);
