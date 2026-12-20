// Node diagnostic for loading the same sources as the guest.
const fs=require("node:fs");
const path=require("node:path");
const res=path.resolve(__dirname,"../res");
let labels=[], next=0;
Object.assign(globalThis,{
  galleryDemo:process.argv[2]||"Switch",
  nativeLog:console.log,nativeIcon(){},nativeClip(){},
  nativeModule:f=>fs.existsSync(path.join(res,f))?fs.readFileSync(path.join(res,f),"utf8"):undefined,
  nativeSignal:()=>next++, nativeTouch(){}, nativeAdd:()=>next++,
  nativeMeasure:(size,s)=>size*s.length/2, nativeCompute(){},nativeBox:()=>[0,0,230,40],
  nativeRect(){},nativeText:(x,y,size,color,s)=>labels.push(s)
});
require(res+"/compiler.js");
require(res+"/api.js");
delete globalThis.setInterval;
require(process.env.BASE_JS||res+"/base.js");
require(process.env.RUNTIME_JS||res+"/runtime.js");
loadApp(nativeModule("gallery/App.tsx"),"gallery/App.tsx");
(async()=>{
  for(let i=0;i<4;i++){
    labels=[];
    runTimers();
    render(1080,850);
    await new Promise(r=>setImmediate(r));
    console.log(i,next,labels.slice(-20));
  }
})().catch(e=>{console.error(e);process.exit(1)});
