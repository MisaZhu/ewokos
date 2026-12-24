// Official Gallery, real TSX and runtime. Stub native geometry and click
// dispatch only. Repeated local updates must agree with a fresh full replay.
const assert=require("node:assert/strict"),fs=require("node:fs"),path=require("node:path");
const res=path.join(__dirname,"../res");
let next=0,list,target=-1,sidebarRows=0,submitted;
Date.now=()=>10000; // hold animation clocks fixed across the two rendering paths
Object.assign(globalThis,{
  galleryDemo:"Switch",nativeLog(){},nativeIcon(){},nativeClip(){},
  nativeModule(f){
    const file=path.join(res,f);
    if(fs.existsSync(file))return fs.readFileSync(file,"utf8");
  },
  nativeSignal:()=>next++,nativeTouch(){},nativeMeasure:(size,s)=>size*s.length/2,
  nativeLayout(w,h,rows){return rows.map(()=>[0,0,200,40]);},
  nativeXwinBegin(){},nativeXwinEvent(){return target;},
  nativeXwinValue(id){assert.equal(id,target);return !list[id].props.__meta.checked;},
  nativeXwinBatch(w,h,rows){submitted=rows;return true;},
  inspectGalleryFrame(rows){list=rows;}
});
delete globalThis.setInterval;
for(const f of ["shader","compiler","standard-web","standard","api","media","webview","base","plot","terminal","runtime"])
  require(path.join(res,f+".js"));
const run=globalThis.withComponent;
globalThis.withComponent=(type,props,fn)=>{
  if(type.name==="SidebarRow")sidebarRows++;
  return run(type,props,fn);
};
const frame=()=>{sidebarRows=0;render(1080,850);};
const switches=()=>list.filter(n=>n.props.__control==="SwitchButton");
const labels=text=>list.filter(n=>n.label===text).length;
const snapshot=()=>list.map(n=>[n.id,n.parent,n.label,n.type,n.args,n.props.disabled,n.props.__meta?.checked]);
loadApp(nativeModule("gallery/App.tsx"),"gallery/App.tsx");
(async()=>{
  for(let i=0;i<5;i++){frame();await new Promise(resolve=>setImmediate(resolve));}
  assert.equal(sidebarRows,75);
  assert.equal(switches().length,9);
  const other=switches()[5];
  for(let i=0;i<8;i++){
    const toggle=switches()[0], on=!toggle.props.__meta.checked;
    const previous=new Set(list);
    target=toggle.id;
    press(2,2);
    frame();
    assert.equal(sidebarRows,0);
    assert(list.filter(n=>previous.has(n)).length>list.length*.75);
    const controls=switches();
    assert.equal(controls[5],other);
    assert.equal(controls[0].props.__meta.checked,on);
    assert.equal(controls[1].props.disabled,!on);
    assert.equal(controls[2].props.disabled,!on);
    assert.equal(labels("Notifications: "+(on?"on":"off")),1);
    assert.equal(labels("Turn on notifications first"),on?0:2);
    assert.equal(labels("Banners, sounds and badges"),on?1:0);
    assert.equal(submitted[target][14].checked,on);
    for(const n of list)assert.equal(n.args[0],n.parent);
  }
  const expected=snapshot();
  frame();
  assert.equal(sidebarRows,75);
  assert.deepEqual(snapshot(),expected);
  console.log("Switch: 8 multi-region edits, no SidebarRow reruns, matches full replay");
})().catch(e=>{console.error(e);process.exitCode=1;});
