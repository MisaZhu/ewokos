const assert=require("node:assert/strict"),fs=require("node:fs"),path=require("node:path");
const res=path.join(__dirname,"../res");
let next=0, list, target=-1;
Object.assign(globalThis,{
  galleryDemo:process.argv[2],nativeLog(){},nativeIcon(){},nativeClip(){},
  nativeModule(f){if(fs.existsSync(path.join(res,f)))return fs.readFileSync(path.join(res,f),"utf8");},
  nativeSignal:()=>next++,nativeTouch(){},nativeMeasure:(size,s)=>size*s.length/2,
  nativeLayout(w,h,rows){return rows.map(()=>[0,0,200,40]);},
  nativeXwinBegin(){},nativeXwinValue(){},nativeXwinBatch(){return true;},nativeXwinEvent(){return target;},
  inspectGalleryFrame(rows){list=rows;}
});
delete globalThis.setInterval;
for(const file of ["shader","compiler","standard-web","standard","api","media","webview","base","plot","terminal","runtime"])require(res+"/"+file+".js");
loadApp(nativeModule("gallery/App.tsx"),"gallery/App.tsx");
(async()=>{
  const renderOnce=()=>render(1080,850);
  for(let i=0;i<5;i++){renderOnce();await new Promise(r=>setImmediate(r));}
  const tw=galleryDemo==="Tailwind";
  const find=text=>list.find(n=>n.label===text);
  const rows=()=>list.map(n=>[n.id,n.parent,n.args[0],n.label,n.type]);
  let hits=0;
  for(let i=0;i<8;i++){
    let btn=find(tw?"Pressed "+i+"×":i%2?"Attention":"Enter");
    while(btn&&!btn.props.onPress)btn=list[btn.parent];
    assert(btn);
    target=btn.id;
    press(2,2);
    renderOnce();
    if(list.regionOwner)hits++;
    assert(find(tw?"Pressed "+(i+1)+"×":i%2?"shake":"popIn"));
    for(const n of list)assert.equal(n.parent,n.args[0]);
  }
  const after=rows();
  renderOnce();
  assert.deepEqual(rows(),after);
  assert.equal(hits,8);
  console.log(galleryDemo,hits,"local updates matched full replay");
})().catch(e=>{console.error(e);process.exitCode=1;});
